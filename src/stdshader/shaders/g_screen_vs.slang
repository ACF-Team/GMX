// The vertex shader GMod's g_* screen effects all compile to: position through cModelViewProj and
// the texcoord. Written from their compiled shaders.

#include "common_vs_fxc.slang"

// g_sobel uses cViewProj
#ifndef G_SCREEN_MATRIX
#define G_SCREEN_MATRIX cModelViewProj
#endif

struct VS_INPUT
{
	float3 vPos						: POSITION;
	float2 vTexCoord				: TEXCOORD0;
};

struct VS_OUTPUT
{
	float4 projPos					: SV_Position;
	float clip[8]					: SV_ClipDistance;
	float4 fog						: FOG;

	float4 texCoord					: TEXCOORD0;
};

VS_OUTPUT main( const VS_INPUT v )
{
	VS_OUTPUT o = ( VS_OUTPUT )0;
	o.fog = 1;	// doesn't write fog, d3d9 then has none
	o.projPos = dx9_position( mul( float4( v.vPos, 1 ), G_SCREEN_MATRIX ), o.clip );
	o.texCoord.xy = v.vTexCoord;
	return o;
}
