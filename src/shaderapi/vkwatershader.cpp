#include "vkwatershader.h"
#include "vkcache.h"
#include "vkshaderc.h"
#include "watertext.h"

#include "water_text.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "tier0/dbg.h"

#include "tier0/memdbgon.h"

struct WaterShader_t
{
	std::string name, text;
	std::vector<uint32_t> code[2];		// the second for a multisampled depth buffer
	std::atomic<bool> bMade = false;
};

struct WaterShaders_t
{
	std::mutex mutex;
	std::condition_variable wake, idle;
	std::deque<std::function<void()>> queue;
	bool bWorking = false;
	std::vector<std::unique_ptr<WaterShader_t>> shaders;
	std::vector<std::string> said;
	std::atomic<bool> bSaid = false;
};

// Never let go of: its thread goes on until the process ends
static WaterShaders_t &Shaders()
{
	static WaterShaders_t *s_pShaders = [] {
		WaterShaders_t *p = new WaterShaders_t;
		std::thread( [p] {
			std::unique_lock<std::mutex> lock( p->mutex );
			for ( ;; )
			{
				p->wake.wait( lock, [p] { return !p->queue.empty(); } );
				const std::function<void()> work = std::move( p->queue.front() );
				p->queue.pop_front();
				p->bWorking = true;
				lock.unlock();
				work();
				lock.lock();
				p->bWorking = false;
				p->idle.notify_all();
			}
		} ).detach();
		return p;
	}();
	return *s_pShaders;
}

void WaterShaderQueue( std::function<void()> work )
{
	WaterShaders_t &s = Shaders();
	std::lock_guard<std::mutex> lock( s.mutex );
	s.queue.push_back( std::move( work ) );
	s.wake.notify_one();
}

void WaterShaderIdle()
{
	WaterShaders_t &s = Shaders();
	std::unique_lock<std::mutex> lock( s.mutex );
	s.queue.clear();
	s.idle.wait( lock, [&s] { return !s.bWorking; } );
}

static void Say( const std::string &name, const std::string &what )
{
	WaterShaders_t &s = Shaders();
	std::lock_guard<std::mutex> lock( s.mutex );
	// the compiler can put a whole struct into a line
	std::string all = "water " + name + ", the usual look instead: ";
	for ( size_t i = 0; i < what.size(); )
	{
		const size_t end = std::min( what.find( '\n', i ), what.size() );
		all += what.substr( i, std::min<size_t>( end - i, 160 ) ) + ( end - i > 160 ? "..." : "" ) + ( end + 1 < what.size() ? "\n" : "" );
		i = end + 1;
	}
	s.said.push_back( all );
	s.bSaid = true;
}

void WaterShaderSay()
{
	WaterShaders_t &s = Shaders();
	if ( !s.bSaid )
		return;
	std::lock_guard<std::mutex> lock( s.mutex );
	for ( const std::string &line : s.said )
		Warning( "%s\n", line.c_str() );
	s.said.clear();
	s.bSaid = false;
}

// Whether all it reads is what the water's layout has. A number outside of a function that isn't static would be read from nowhere
static bool ReadsKnown( const std::vector<uint32_t> &code )
{
	enum { OP_DECORATE = 71, OP_VARIABLE = 59, BINDING = 33, UNIFORM_CONSTANT = 0, UNIFORM = 2, PUSH_CONSTANT = 9, STORAGE_BUFFER = 12, MATERIAL = 1, SAMPLED = 22, SAMPLERS = 26, LAST = 29 };
	std::vector<std::pair<uint32_t, uint32_t>> bindings;
	uint32_t used = 0;
	for ( size_t i = 5; i < code.size() && ( code[i] >> 16 ); i += code[i] >> 16 )
	{
		const uint32_t op = code[i] & 0xFFFF, words = code[i] >> 16;
		if ( op == OP_DECORATE && words == 4 && code[i + 2] == BINDING )
			bindings.push_back( { code[i + 1], code[i + 3] } );
		if ( op != OP_VARIABLE || words < 4 )
			continue;
		const uint32_t from = code[i + 3];
		if ( from == PUSH_CONSTANT || from == STORAGE_BUFFER )
			return false;
		if ( from != UNIFORM_CONSTANT && from != UNIFORM )
			continue;
		uint32_t binding = ~0u;
		for ( const auto &b : bindings )
			binding = b.first == code[i + 2] ? b.second : binding;
		if ( binding > LAST || ( used & ( 1u << binding ) ) || ( from == UNIFORM ? binding > MATERIAL : binding <= MATERIAL || ( binding > SAMPLED && binding < SAMPLERS ) ) )
			return false;
		used |= 1u << binding;
	}
	return true;
}

static void Make( WaterShader_t &shader )
{
	const std::string water( gmx::water::water, gmx::water::waterSize );
	std::string text, checked, error;
	// its own line numbers go through all of it
	if ( !ShadercPreprocess( "#define GMX_WATER 1\n#line 1\n" + shader.text, shader.name.c_str(), text, error ) || !CheckWaterLook( text, checked, error ) )
	{
		Say( shader.name, error );
		return;
	}
	const std::string whole = WaterLookSource( water, checked );
	char name[64];
	for ( int i = 0; i < 2; i++ )
	{
		const std::string source = ( i ? "#define SAMPLES\n" : "" ) + whole;
		std::vector<uint8_t> kept;
		snprintf( name, sizeof( name ), "water_%016llx.spv", (unsigned long long)VkCacheHash( source.data(), source.size() ) );
		std::vector<uint32_t> code;
		if ( VkCacheLoad( name, kept ) && kept.size() > 20 && kept.size() % 4 == 0 )
			code.assign( (const uint32_t *)kept.data(), (const uint32_t *)( kept.data() + kept.size() ) );
		else if ( !ShadercCompileHLSL( source, shader.name.c_str(), code, error ) )
		{
			Say( shader.name, error );
			return;
		}
		if ( !ReadsKnown( code ) )
		{
			Say( shader.name, "what's outside of functions has to be static const" );
			return;
		}
		if ( kept.empty() )
			VkCacheSave( name, code.data(), code.size() * 4 );
		shader.code[i] = std::move( code );
	}
	shader.bMade = true;
}

int WaterShaderNumber( const char *pName, const char *pText )
{
	WaterShaders_t &s = Shaders();
	WaterShader_t *pShader = nullptr;
	int nShader = 0;
	{
		std::lock_guard<std::mutex> lock( s.mutex );
		for ( size_t i = 0; i < s.shaders.size(); i++ )
		{
			if ( s.shaders[i]->text == pText )
				return (int)i + 1;
		}
		s.shaders.push_back( std::unique_ptr<WaterShader_t>( new WaterShader_t ) );
		pShader = s.shaders.back().get();
		pShader->name = pName;
		pShader->text = pText;
		nShader = (int)s.shaders.size();
	}
	WaterShaderQueue( [pShader] { Make( *pShader ); } );
	return nShader;
}

const std::vector<uint32_t> *WaterShaderCode( int nShader, bool bSamples )
{
	WaterShaders_t &s = Shaders();
	std::lock_guard<std::mutex> lock( s.mutex );
	if ( nShader < 1 || nShader > (int)s.shaders.size() || !s.shaders[nShader - 1]->bMade )
		return nullptr;
	return &s.shaders[nShader - 1]->code[bSamples];
}
