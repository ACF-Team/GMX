#include "watertext.h"

#include <algorithm>
#include <map>
#include <set>
#include <stdlib.h>
#include <string.h>
#include <vector>

struct Token_t
{
	enum Kind_t { NAME, NUMBER, MARK } kind;
	std::string text;
	size_t at;				// in the text
	int line;
};

static bool IsNamePart( char c )
{
	return ( c >= 'a' && c <= 'z' ) || ( c >= 'A' && c <= 'Z' ) || ( c >= '0' && c <= '9' ) || c == '_';
}

// Its words. Directives and comments aren't any
static bool Tokens( const std::string &text, std::vector<Token_t> &out, std::string &error )
{
	int line = 1;
	bool bLineStart = true;
	for ( size_t i = 0; i < text.size(); )
	{
		const char c = text[i];
		if ( c == '\n' )
		{
			line++;
			i++;
			bLineStart = true;
			continue;
		}
		if ( c == ' ' || c == '\t' || c == '\r' )
		{
			i++;
			continue;
		}
		if ( c == '#' && bLineStart )
		{
			const size_t end = std::min( text.find( '\n', i ), text.size() );
			// the line after it is that one
			if ( text.compare( i, 5, "#line" ) == 0 )
				line = atoi( text.c_str() + i + 5 ) - 1;
			i = end;
			continue;
		}
		bLineStart = false;
		if ( text.compare( i, 2, "//" ) == 0 )
		{
			i = std::min( text.find( '\n', i ), text.size() );
			continue;
		}
		if ( text.compare( i, 2, "/*" ) == 0 )
		{
			const size_t end = text.find( "*/", i + 2 );
			for ( size_t k = i; k < std::min( end, text.size() ); k++ )
				line += text[k] == '\n';
			i = end == std::string::npos ? text.size() : end + 2;
			continue;
		}
		if ( c == '"' || c == '\'' || c == '\\' || c == '#' || (unsigned char)c >= 128 )
		{
			error = "line " + std::to_string( line ) + ": what's that " + ( (unsigned char)c >= 128 ? std::string( "letter" ) : std::string( 1, c ) );
			return false;
		}
		size_t end = i + 1;
		if ( ( c >= '0' && c <= '9' ) || ( c == '.' && i + 1 < text.size() && text[i + 1] >= '0' && text[i + 1] <= '9' ) )
		{
			while ( end < text.size() && ( IsNamePart( text[end] ) || text[end] == '.' || ( ( text[end] == '+' || text[end] == '-' ) && ( text[end - 1] == 'e' || text[end - 1] == 'E' ) && text.compare( i, 2, "0x" ) ) ) )
				end++;
			out.push_back( { Token_t::NUMBER, text.substr( i, end - i ), i, line } );
		}
		else if ( IsNamePart( c ) )
		{
			while ( end < text.size() && IsNamePart( text[end] ) )
				end++;
			out.push_back( { Token_t::NAME, text.substr( i, end - i ), i, line } );
		}
		else
			out.push_back( { Token_t::MARK, std::string( 1, c ), i, line } );
		i = end;
	}
	return true;
}

namespace
{
	// What a look can't have: resources of its own have no place to come from, and the rest isn't for one
	const char *const s_Banned[] = { "register", "packoffset", "cbuffer", "tbuffer", "groupshared", "SamplerState", "SamplerComparisonState", "sampler", "sampler1D", "sampler2D",
		"sampler3D", "samplerCUBE", "sampler_state", "Texture1D", "Texture1DArray", "Texture2DArray", "Texture2DMS", "Texture2DMSArray", "Texture3D", "TextureCube", "TextureCubeArray",
		"Buffer", "ByteAddressBuffer", "StructuredBuffer", "ConstantBuffer", "TextureBuffer", "AppendStructuredBuffer", "ConsumeStructuredBuffer", "namespace", "class", "interface",
		"technique", "technique10", "technique11", "pass", "numthreads", "asm", "goto", "extern", "volatile", "export", "main" };
	const struct { const char *name; int work; } s_Work[] = { { "tex2D", 16 }, { "tex2Dlod", 16 }, { "tex2Dbias", 16 }, { "tex2Dgrad", 16 }, { "Sample", 16 }, { "SampleLevel", 16 },
		{ "SampleBias", 16 }, { "SampleGrad", 16 }, { "Load", 16 }, { "Gather", 16 }, { "Behind", 100 }, { "DepthBehind", 60 }, { "Mirrored", 1000 }, { "Sky", 100 }, { "Usual", 2000 }, { "Fresnel", 20 },
		{ "Hazed", 20 }, { "Tile", 20 } };

	struct Loop_t
	{
		size_t from, to;		// what's between its brackets that's asked each time around, in tokens
		int work;
	};

	struct Function_t
	{
		size_t from, to;		// its brackets and body
		long long work = -1;	// what it does without its loops, -2 while that's looked for
		long long whole = 0;	// with each loop gone around once
	};

	class Checker
	{
	public:
		explicit Checker( std::vector<Token_t> &tokens ) : t( tokens ) {}
		std::string error;
		std::vector<Loop_t> loops;

		bool Run()
		{
			for ( size_t i = 0; i < t.size(); i++ )
			{
				const std::string &name = t[i].text;
				if ( t[i].kind != Token_t::NAME )
					continue;
				if ( std::any_of( std::begin( s_Banned ), std::end( s_Banned ), [&]( const char *p ) { return name == p; } ) || name.compare( 0, 2, "RW" ) == 0 )
					return Wrong( i, name + " isn't for a look" );
				if ( name.compare( 0, 4, "gmx_" ) == 0 )
					return Wrong( i, "names from gmx_ on aren't for a look" );
			}
			if ( !FindFunctions() )
				return false;
			for ( auto &f : functions )
			{
				if ( !Work( f.first ) )
					return false;
			}
			const auto look = functions.find( "Look" );
			if ( look == functions.end() )
			{
				error = "it has no float4 Look( Water w )";
				return false;
			}
			if ( look->second.work > WATER_WORK )
			{
				error = "it does too much: " + std::to_string( look->second.work ) + ", and " + std::to_string( WATER_WORK ) + " is the most";
				return false;
			}
			return true;
		}

	private:
		bool Wrong( size_t i, const std::string &what )
		{
			if ( error.empty() )
				error = "line " + std::to_string( t[std::min( i, t.size() - 1 )].line ) + ": " + what;
			return false;
		}

		bool Is( size_t i, const char *p ) const { return i < t.size() && t[i].text == p; }

		// The token that ends what starts at i
		size_t Match( size_t i )
		{
			const std::string open = t[i].text, close = open == "(" ? ")" : open == "{" ? "}" : "]";
			int deep = 0;
			for ( ; i < t.size(); i++ )
			{
				deep += t[i].text == open;
				deep -= t[i].text == close;
				if ( !deep )
					return i;
			}
			Wrong( i, "a " + open + " with no " + close );
			return std::string::npos;
		}

		static bool IsControl( const std::string &name ) { return name == "if" || name == "for" || name == "while" || name == "switch" || name == "return"; }

		bool FindFunctions()
		{
			int deep = 0, brackets = 0;
			for ( size_t i = 0; i < t.size(); i++ )
			{
				const std::string &c = t[i].text;
				brackets += c == "(" || c == "[";
				brackets -= c == ")" || c == "]";
				deep += c == "{";
				deep -= c == "}";
				if ( deep < 0 || brackets < 0 )
					return Wrong( i, "a " + c + " too many" );
				if ( c == "Texture2D" && !brackets )
					return Wrong( i, "a look's textures are basetexture and texture1 to texture3" );
				if ( t[i].kind != Token_t::NAME || !Is( i + 1, "(" ) || IsControl( c ) || !i || ( t[i - 1].kind != Token_t::NAME && t[i - 1].text != ">" ) || IsControl( t[i - 1].text ) || t[i - 1].text == "else" || t[i - 1].text == "do" )
					continue;
				size_t end = Match( i + 1 );
				if ( end == std::string::npos )
					return false;
				end++;
				if ( Is( end, ":" ) )
					end += 2;
				if ( !Is( end, "{" ) )
					continue;
				const size_t last = Match( end );
				if ( last == std::string::npos )
					return false;
				// of one name each of them counts
				Function_t &f = functions[c];
				if ( f.work == -1 && f.whole == 0 && f.to == 0 )
				{
					f.from = i + 1;
					f.to = last;
				}
				else
					more[c].push_back( { i + 1, last } );
			}
			return deep || brackets ? Wrong( t.size(), "a bracket is left open" ) : true;
		}

		bool Work( const std::string &name )
		{
			Function_t &f = functions[name];
			if ( f.work >= 0 )
				return true;
			if ( f.work == -2 )
				return Wrong( f.from, name + " calls itself" );
			f.work = -2;
			long long work = 0, whole = 0;
			std::vector<std::pair<size_t, size_t>> bodies = { { f.from, f.to } };
			for ( const auto &m : more[name] )
				bodies.push_back( m );
			for ( const auto &b : bodies )
			{
				if ( !Span( b.first, b.second + 1, work, whole ) )
					return false;
			}
			f.work = std::min( work, 1ll << 30 );
			f.whole = std::min( whole, 1ll << 30 );
			// all of them are put into one another
			return f.whole <= WATER_WORK * 4ll ? true : Wrong( f.from, name + " is too long" );
		}

		// The tokens from i to end, a loop's own aside
		bool Span( size_t i, size_t end, long long &work, long long &whole )
		{
			while ( i < end )
			{
				if ( t[i].kind == Token_t::NAME && ( t[i].text == "for" || t[i].text == "while" || t[i].text == "do" ) )
				{
					if ( !Loop( i, end, whole ) )
						return false;
					continue;
				}
				if ( !One( i, work, whole ) )
					return false;
				i++;
			}
			return true;
		}

		bool One( size_t i, long long &work, long long &whole )
		{
			long long its = 1, itsWhole = 1;
			if ( t[i].kind == Token_t::NAME && Is( i + 1, "(" ) )
			{
				if ( functions.count( t[i].text ) && functions[t[i].text].from != i + 1 )
				{
					if ( !Work( t[i].text ) )
						return false;
					its = functions[t[i].text].work;
					itsWhole = functions[t[i].text].whole;
				}
				for ( const auto &w : s_Work )
					its = itsWhole = t[i].text == w.name ? w.work : its;
			}
			work = std::min( work + its, 1ll << 30 );
			whole = std::min( whole + itsWhole, 1ll << 30 );
			return true;
		}

		// Where a statement ends, past its last token
		size_t Statement( size_t i )
		{
			if ( i >= t.size() )
				return std::string::npos;
			if ( Is( i, "[" ) )
			{
				const size_t end = Match( i );
				return end == std::string::npos ? end : Statement( end + 1 );
			}
			if ( Is( i, "{" ) )
			{
				const size_t end = Match( i );
				return end == std::string::npos ? end : end + 1;
			}
			if ( Is( i, "do" ) )
			{
				size_t end = Statement( i + 1 );
				if ( end == std::string::npos || !Is( end, "while" ) || !Is( end + 1, "(" ) || ( end = Match( end + 1 ) ) == std::string::npos )
					return std::string::npos;
				return end + 2;
			}
			if ( ( Is( i, "if" ) || Is( i, "for" ) || Is( i, "while" ) || Is( i, "switch" ) ) && Is( i + 1, "(" ) )
			{
				const bool bIf = Is( i, "if" );
				size_t end = Match( i + 1 );
				end = end == std::string::npos ? end : Statement( end + 1 );
				return bIf && end != std::string::npos && Is( end, "else" ) ? Statement( end + 1 ) : end;
			}
			for ( ; i < t.size() && !Is( i, ";" ); i++ )
			{
				if ( Is( i, "(" ) || Is( i, "{" ) || Is( i, "[" ) )
				{
					i = Match( i );
					if ( i == std::string::npos )
						return i;
				}
				else if ( Is( i, "}" ) )
					return std::string::npos;
			}
			return i < t.size() ? i + 1 : std::string::npos;
		}

		bool Loop( size_t &i, size_t end, long long &whole )
		{
			const size_t first = i;
			const bool bDo = Is( i, "do" );
			const size_t past = bDo ? Statement( i ) : Is( i + 1, "(" ) ? Statement( i ) : std::string::npos;
			if ( past == std::string::npos || past > end )
				return Wrong( first, "a loop that doesn't end" );
			long long work = 1;
			Loop_t loop = {};
			if ( bDo )
			{
				const size_t body = Statement( i + 1 );
				if ( !Span( i + 1, body, work, whole ) || !Span( body + 1, past, work, whole ) )
					return false;
				loop.from = body + 2;
				loop.to = past - 2;
			}
			else
			{
				const size_t close = Match( i + 1 );
				if ( !Span( i + 1, past, work, whole ) )
					return false;
				loop.from = i + 2;
				loop.to = close;
				if ( Is( i, "for" ) )
				{
					std::vector<size_t> ends;
					for ( size_t k = i + 2; k < close; k++ )
					{
						if ( Is( k, "(" ) || Is( k, "[" ) || Is( k, "{" ) )
							k = Match( k );
						else if ( Is( k, ";" ) )
							ends.push_back( k );
					}
					if ( ends.size() != 2 )
						return Wrong( first, "a for wants two ;" );
					loop.from = ends[0] + 1;
					loop.to = ends[1];
				}
			}
			if ( work > WATER_WORK )
				return Wrong( first, "what's in this loop does too much" );
			loop.work = (int)work;
			loops.push_back( loop );
			i = past;
			return true;
		}

		std::vector<Token_t> &t;
		std::map<std::string, Function_t> functions;
		std::map<std::string, std::vector<std::pair<size_t, size_t>>> more;	// others of the same name
	};
}

bool CheckWaterLook( const std::string &text, std::string &checked, std::string &error )
{
	if ( text.size() > 256 * 1024 )
	{
		error = "it's too long";
		return false;
	}
	std::vector<Token_t> tokens;
	if ( !Tokens( text, tokens, error ) )
		return false;
	if ( tokens.empty() )
	{
		error = "there's nothing in it";
		return false;
	}
	Checker checker( tokens );
	if ( !checker.Run() )
	{
		error = checker.error;
		return false;
	}
	std::map<size_t, std::string> in;
	for ( const Loop_t &loop : checker.loops )
	{
		// a loop of a function that's looked at twice is the same one
		const bool bAsks = loop.from < loop.to;
		in[tokens[loop.from].at] = "gmx_More( " + std::to_string( loop.work ) + " )" + ( bAsks ? " && ( " : "" );
		if ( bAsks )
			in[tokens[loop.to].at] = " )";
	}
	checked.clear();
	size_t from = 0;
	for ( const auto &i : in )
	{
		checked += text.substr( from, i.first - from ) + i.second;
		from = i.first;
	}
	checked += text.substr( from );
	return true;
}

// The names something declares at its outermost, and in its cbuffers
static std::set<std::string> OwnNames( const std::vector<Token_t> &t )
{
	std::set<std::string> names;
	int deep = 0, brackets = 0;
	bool bBuffer = false, bValue = false;
	for ( size_t i = 0; i < t.size(); i++ )
	{
		const std::string &c = t[i].text;
		if ( c == "(" || c == "[" )
			brackets++;
		else if ( c == ")" || c == "]" )
			brackets--;
		else if ( c == "{" )
			deep++;
		else if ( c == "}" )
		{
			deep--;
			bBuffer = bBuffer && deep;
		}
		else if ( c == ";" || ( c == "," && !deep && !brackets ) )
			bValue = false;
		else if ( c == "cbuffer" )
			bBuffer = true;
		if ( brackets || t[i].kind != Token_t::NAME || i + 1 >= t.size() || !i )
			continue;
		const std::string &next = t[i + 1].text, &before = t[i - 1].text;
		if ( before == "struct" || before == "cbuffer" )
			names.insert( c );
		else if ( ( deep == 0 || ( deep == 1 && bBuffer ) ) && !bValue && ( next == ";" || next == "=" || next == "[" || next == "," || next == "(" ) && ( t[i - 1].kind == Token_t::NAME || before == ">" || before == "," ) )
			names.insert( c );
		bValue = bValue || ( deep == 0 && next == "=" );
	}
	return names;
}

std::string WaterLookSource( const std::string &water, const std::string &checked )
{
	static const char mark[] = "//ARTIST";
	const size_t at = water.find( mark );
	if ( at == std::string::npos )
		return std::string();
	const std::string known = water.substr( 0, at ), own = water.substr( at + sizeof( mark ) - 1 );
	std::vector<Token_t> before, tokens;
	std::string error;
	Tokens( known, before, error );
	Tokens( own, tokens, error );
	std::set<std::string> names = OwnNames( tokens );
	for ( const std::string &name : OwnNames( before ) )
		names.erase( name );
	names.erase( "main" );
	std::string renamed;
	size_t from = 0;
	for ( size_t i = 0; i < tokens.size(); i++ )
	{
		if ( tokens[i].kind != Token_t::NAME || !names.count( tokens[i].text ) || ( i && tokens[i - 1].text == "." ) )
			continue;
		renamed += own.substr( from, tokens[i].at - from ) + "gmx_";
		from = tokens[i].at;
	}
	renamed += own.substr( from );
	return "#define ARTIST\n" + known + "static int gmx_left = " + std::to_string( WATER_WORK ) + ";\nbool gmx_More( int much ) { gmx_left -= much; return gmx_left > 0; }\n#line 1\n" + checked +
		"\n#line " + std::to_string( WATER_OWN_LINES ) + "\n" + renamed;
}
