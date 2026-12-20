// TARGETS: ps20 ps20b

#include "common_ps_fxc.slang"

DX9_SAMPLER( 0 ) Sampler2D TexSampler;

#define g_flDimValue c[0].x

struct PS_INPUT
{
	float4 fragCoord				: SV_Position;
	float4 fog						: FOG;
	float4 baseTexCoord				: TEXCOORD0;		// Base texture coordinate
};

float4 main( PS_INPUT i ) : SV_Target
{
	float4 result = tex2D( TexSampler, i.baseTexCoord.xy );

	// Scale by dim value before computing luminance below
	result.rgb *= saturate( g_flDimValue );

	// Store max color component in alpha for alpha blend of one/invSrcAlpha
	float flLuminance = max( result.r, max( result.g, result.b ) );
	result.a = pow( flLuminance, 0.8f );

	return dx9_output( result.rgba, i.fragCoord, i.fog );
}
