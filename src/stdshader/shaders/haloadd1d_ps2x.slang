// TARGETS: ps20 ps20b

#include "common_ps_fxc.slang"

DX9_SAMPLER( 0 ) Sampler2D TexSampler;
DX9_SAMPLER( 1 ) Sampler2D TexRed;
DX9_SAMPLER( 2 ) Sampler2D TexGreen;
DX9_SAMPLER( 3 ) Sampler2D TexBlue;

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

	// Fetch into 1D textures based on the intensity of each color channel and sum
	// a scalar coordinate goes to both of tex2D's
	float4 vRed = tex2D( TexRed, pow( result.r, 0.45 ).xx );
	float4 vGreen = tex2D( TexGreen, pow( result.g, 0.45 ).xx );
	float4 vBlue = tex2D( TexBlue, pow( result.b, 0.45 ).xx );
	result.rgb = vRed.rgb + vGreen.rgb + vBlue.rgb;

	// Store max color component in alpha for alpha blend of one/invSrcAlpha
	float flLuminance = max( result.r, max( result.g, result.b ) );
	result.a = flLuminance;

	return dx9_output( result.rgba, i.fragCoord, i.fog );
}
