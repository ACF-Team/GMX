#include "vkshaderc.h"

#include <windows.h>
#include <shaderc/shaderc.h>
#include <mutex>

struct ShadercApi_t
{
	decltype( &shaderc_compiler_initialize ) compilerInit;
	decltype( &shaderc_compile_options_initialize ) optionsInit;
	decltype( &shaderc_compile_options_set_target_env ) setTargetEnv;
	decltype( &shaderc_compile_options_set_optimization_level ) setOptimization;
	decltype( &shaderc_compile_options_set_source_language ) setLanguage;
	decltype( &shaderc_compile_into_spv ) compile;
	decltype( &shaderc_compile_into_preprocessed_text ) preprocess;
	decltype( &shaderc_result_get_compilation_status ) status;
	decltype( &shaderc_result_get_error_message ) errorMessage;
	decltype( &shaderc_result_get_bytes ) bytes;
	decltype( &shaderc_result_get_length ) length;
	decltype( &shaderc_result_release ) release;

	shaderc_compiler_t compiler;
	shaderc_compile_options_t options;
	shaderc_compiler_t hlslCompiler;
	shaderc_compile_options_t hlslOptions;
};

static ShadercApi_t *s_pApi;
static std::mutex s_Mutex;

static HMODULE LoadShaderc()
{
	// next to us first, then the Vulkan SDK
	HMODULE hSelf = nullptr;
	GetModuleHandleExA( GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)&LoadShaderc, &hSelf );
	char path[MAX_PATH];
	if ( GetModuleFileNameA( hSelf, path, MAX_PATH ) )
	{
		char *pSlash = strrchr( path, '\\' );
		if ( pSlash )
		{
			strcpy( pSlash + 1, "shaderc_shared.dll" );
			if ( HMODULE h = LoadLibraryA( path ) )
				return h;
		}
	}
	char sdk[MAX_PATH];
	if ( GetEnvironmentVariableA( "VULKAN_SDK", sdk, MAX_PATH ) )
	{
		strcat_s( sdk, "\\Bin\\shaderc_shared.dll" );
		if ( HMODULE h = LoadLibraryA( sdk ) )
			return h;
	}
	return nullptr;
}

static ShadercApi_t *Api()
{
	static bool s_bTried;
	if ( s_bTried )
		return s_pApi;
	s_bTried = true;

	HMODULE h = LoadShaderc();
	if ( !h )
		return nullptr;
	ShadercApi_t api = {};
#define LOAD( field, name ) api.field = (decltype( api.field ))GetProcAddress( h, #name ); if ( !api.field ) return nullptr;
	LOAD( compilerInit, shaderc_compiler_initialize );
	LOAD( optionsInit, shaderc_compile_options_initialize );
	LOAD( setTargetEnv, shaderc_compile_options_set_target_env );
	LOAD( setOptimization, shaderc_compile_options_set_optimization_level );
	LOAD( setLanguage, shaderc_compile_options_set_source_language );
	LOAD( compile, shaderc_compile_into_spv );
	LOAD( preprocess, shaderc_compile_into_preprocessed_text );
	LOAD( status, shaderc_result_get_compilation_status );
	LOAD( errorMessage, shaderc_result_get_error_message );
	LOAD( bytes, shaderc_result_get_bytes );
	LOAD( length, shaderc_result_get_length );
	LOAD( release, shaderc_result_release );
#undef LOAD
	api.compiler = api.compilerInit();
	api.options = api.optionsInit();
	api.setTargetEnv( api.options, shaderc_target_env_vulkan, shaderc_env_version_vulkan_1_3 );
	api.setOptimization( api.options, shaderc_optimization_level_performance );
	api.hlslCompiler = api.compilerInit();
	api.hlslOptions = api.optionsInit();
	api.setTargetEnv( api.hlslOptions, shaderc_target_env_vulkan, shaderc_env_version_vulkan_1_3 );
	api.setOptimization( api.hlslOptions, shaderc_optimization_level_performance );
	api.setLanguage( api.hlslOptions, shaderc_source_language_hlsl );
	s_pApi = new ShadercApi_t( api );
	return s_pApi;
}

bool ShadercAvailable()
{
	std::lock_guard<std::mutex> lock( s_Mutex );
	return Api() != nullptr;
}

bool ShadercCompile( const std::string &glsl, bool bPixel, const char *pName, std::vector<uint32_t> &spirv, std::string &error )
{
	std::lock_guard<std::mutex> lock( s_Mutex );
	ShadercApi_t *api = Api();
	if ( !api )
	{
		error = "no shaderc_shared.dll";
		return false;
	}
	shaderc_compilation_result_t r = api->compile( api->compiler, glsl.data(), glsl.size(),
		bPixel ? shaderc_fragment_shader : shaderc_vertex_shader, pName ? pName : "shader", "main", api->options );
	bool ok = api->status( r ) == shaderc_compilation_status_success;
	if ( ok )
	{
		size_t n = api->length( r );
		spirv.resize( n / 4 );
		memcpy( spirv.data(), api->bytes( r ), n );
	}
	else
	{
		error = api->errorMessage( r );
	}
	api->release( r );
	return ok;
}

// What it gives back as bytes
static bool ShadercHLSL( const std::string &hlsl, const char *pName, bool bPreprocess, std::string &out, std::string &error )
{
	static std::mutex s_HLSLMutex;
	ShadercApi_t *api;
	{
		std::lock_guard<std::mutex> lock( s_Mutex );
		api = Api();
	}
	if ( !api )
	{
		error = "no shaderc_shared.dll";
		return false;
	}
	std::lock_guard<std::mutex> lock( s_HLSLMutex );
	const auto run = bPreprocess ? api->preprocess : api->compile;
	shaderc_compilation_result_t r = run( api->hlslCompiler, hlsl.data(), hlsl.size(), shaderc_fragment_shader, pName, "main", api->hlslOptions );
	const bool ok = api->status( r ) == shaderc_compilation_status_success;
	if ( ok )
		out.assign( api->bytes( r ), api->length( r ) );
	else
		error = api->errorMessage( r );
	api->release( r );
	return ok;
}

bool ShadercPreprocess( const std::string &hlsl, const char *pName, std::string &out, std::string &error )
{
	return ShadercHLSL( hlsl, pName, true, out, error );
}

bool ShadercCompileHLSL( const std::string &hlsl, const char *pName, std::vector<uint32_t> &spirv, std::string &error )
{
	std::string bytes;
	if ( !ShadercHLSL( hlsl, pName, false, bytes, error ) )
		return false;
	spirv.resize( bytes.size() / 4 );
	memcpy( spirv.data(), bytes.data(), spirv.size() * 4 );
	return true;
}
