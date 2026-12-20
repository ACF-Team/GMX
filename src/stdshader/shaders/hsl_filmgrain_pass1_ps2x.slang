// STATIC: "CONVERT_TO_SRGB" "0..1"	[ps20b][= g_pHardwareConfig->NeedsShaderSRGBConversion()] [PC]
// STATIC: "CONVERT_TO_SRGB" "0..0"	[= 0] [XBOX]

// TARGETS: ps20 ps20b

#define HDRTYPE HDR_TYPE_NONE
#include "common_ps_fxc.slang"

DX9_SAMPLER( 0 ) Sampler2D InputSampler;
DX9_SAMPLER( 1 ) Sampler2D FilmGrain;

#define vNoiseScale c[0]

struct PS_INPUT
{
	float4 fragCoord				: SV_Position;
	float4 fog						: FOG;
	float4 inputImageCoords	: TEXCOORD0;	// Input image having grain added
	float4 filmGrainCoords	: TEXCOORD1;	// Tiling film grain texture
};

float4 main( PS_INPUT i ) : SV_Target
{
	float3 hsl = RGBtoHSL( tex2D( InputSampler, i.inputImageCoords.xy ) ).xyz;
	float3 hslNoise = tex2D( FilmGrain, i.filmGrainCoords.xy ).xyz * 2.0f - 1.0f;

	hsl += hslNoise * vNoiseScale.xyz * float3( 0.5f, 1.0f, 1.0f );

	return dx9_output( FinalOutput( float4 ( hsl, 1.0f  ), 0, PIXEL_FOG_TYPE_NONE, TONEMAP_SCALE_NONE ), i.fragCoord, i.fog );
}
