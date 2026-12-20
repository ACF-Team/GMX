// STATIC: "CONVERT_TO_SRGB" "0..1"	[ps20b][= g_pHardwareConfig->NeedsShaderSRGBConversion()] [PC]
// STATIC: "CONVERT_TO_SRGB" "0..0"	[= 0] [XBOX]

// TARGETS: ps20 ps20b

#define HDRTYPE HDR_TYPE_NONE
#include "common_ps_fxc.slang"

DX9_SAMPLER( 0 ) Sampler2D BaseTextureSampler;

struct PS_INPUT
{
	float4 fragCoord				: SV_Position;
	float4 fog						: FOG;
	float4 baseTexCoord				: TEXCOORD0;
};
	   
float4 main( PS_INPUT i ) : SV_Target
{
	HALF4 result;
	HALF4 baseColor; 
	HALF maxValue;

	baseColor = tex2D( BaseTextureSampler, i.baseTexCoord.xy );
	maxValue = max( baseColor.r, baseColor.g );
	maxValue = max( baseColor.b, maxValue );
	result = maxValue;
	result.a = 1.0f;
	return dx9_output( FinalOutput( result, 0, PIXEL_FOG_TYPE_NONE, TONEMAP_SCALE_NONE ), i.fragCoord, i.fog );
}
