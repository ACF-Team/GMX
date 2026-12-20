// STATIC: "CONVERT_TO_SRGB" "0..1"	[ps20b][= g_pHardwareConfig->NeedsShaderSRGBConversion()] [PC]
// STATIC: "CONVERT_TO_SRGB" "0..0"	[= 0] [XBOX]

// TARGETS: ps20 ps20b

#define HDRTYPE HDR_TYPE_NONE
#include "common_ps_fxc.slang"

DX9_SAMPLER( 0 ) Sampler2D InputSampler;

struct PS_INPUT
{
	float4 fragCoord				: SV_Position;
	float4 fog						: FOG;
	float4 inputImageCoords	: TEXCOORD0;	// Input image
	float4 filmGrainCoords	: TEXCOORD1;	// Tiling film grain texture
};

float4 main( PS_INPUT i ) : SV_Target
{
	return dx9_output( FinalOutput( HSLtoRGB( tex2D( InputSampler, i.inputImageCoords.xy ) ), 0, PIXEL_FOG_TYPE_NONE, TONEMAP_SCALE_NONE ), i.fragCoord, i.fog );
}
