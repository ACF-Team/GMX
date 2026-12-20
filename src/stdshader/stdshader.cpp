// gmx_stdshader.dll, the native shader table every shaderapi can pull from.
// The C++ shader classes are the game's own, in stdshader_dx9.dll

#include <stdlib.h>
#include <string.h>

#include "inativeshaders.h"

#ifdef GMX_STDSHADER_BLOB
#include <windows.h>
#endif

extern const NativeShader_t g_NativeShaders[];
extern const int g_nNativeShaders;

#ifdef GMX_STDSHADER_BLOB
extern const NativeCodeFixup_t g_NativeCodeFixups[];
extern const int g_nNativeCodeFixups;

// The code is a resource, GMX_NATIVE_SHADERS, which the table is pointed into. Copied out to keep it aligned
static bool LoadCode()
{
	static int s_nLoaded = 0;
	if ( s_nLoaded )
		return s_nLoaded > 0;
	s_nLoaded = -1;
	HMODULE hModule = nullptr;
	if ( !GetModuleHandleExA( GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)&LoadCode, &hModule ) )
		return false;
	HRSRC hInfo = FindResourceA( hModule, "GMX_NATIVE_SHADERS", MAKEINTRESOURCEA( 10 ) );	// RT_RCDATA
	HGLOBAL hData = hInfo ? LoadResource( hModule, hInfo ) : nullptr;
	const void *pData = hData ? LockResource( hData ) : nullptr;
	DWORD nSize = hInfo ? SizeofResource( hModule, hInfo ) : 0;
	if ( !pData || !nSize )
		return false;
	unsigned char *pCode = (unsigned char *)_aligned_malloc( nSize, 16 );
	if ( !pCode )
		return false;
	memcpy( pCode, pData, nSize );
	for ( int i = 0; i < g_nNativeCodeFixups; i++ )
	{
		const NativeCodeFixup_t &fixup = g_NativeCodeFixups[i];
		if ( fixup.offset + fixup.code->size > nSize )
			return false;
		fixup.code->data = pCode + fixup.offset;
	}
	s_nLoaded = 1;
	return true;
}
#else
static bool LoadCode()
{
	return true;
}
#endif

class CNativeShaders : public INativeShaders
{
public:
	int GetShaderCount() override
	{
		return LoadCode() ? g_nNativeShaders : 0;
	}

	const NativeShader_t *GetShader( int i ) override
	{
		return LoadCode() && i >= 0 && i < g_nNativeShaders ? &g_NativeShaders[i] : nullptr;
	}
};

static CNativeShaders s_NativeShaders;

// tier1's CreateInterface, without pulling in tier0
extern "C" __declspec( dllexport ) void *CreateInterface( const char *pName, int *pReturnCode )
{
	if ( pName && !strcmp( pName, NATIVE_SHADERS_INTERFACE_VERSION ) )
	{
		if ( pReturnCode )
			*pReturnCode = 0;
		return static_cast<INativeShaders *>( &s_NativeShaders );
	}
	if ( pReturnCode )
		*pReturnCode = 1;
	return nullptr;
}
