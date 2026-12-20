// gmx_stdshader.dll, the native shader table every shaderapi can pull from.
// The C++ shader classes are the game's own, in stdshader_dx9.dll

#include <string.h>

#include "inativeshaders.h"

extern const NativeShader_t g_NativeShaders[];
extern const int g_nNativeShaders;

class CNativeShaders : public INativeShaders
{
public:
	int GetShaderCount() override
	{
		return g_nNativeShaders;
	}

	const NativeShader_t *GetShader( int i ) override
	{
		return i >= 0 && i < g_nNativeShaders ? &g_NativeShaders[i] : nullptr;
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
