// STATIC: "CONVERT_TO_SRGB" "0..1"	[ps20b][= g_pHardwareConfig->NeedsShaderSRGBConversion()] [PC]
// STATIC: "CONVERT_TO_SRGB" "0..0"	[= 0] [XBOX]

// TARGETS: ps20 ps20b

#define HDRTYPE HDR_TYPE_NONE
#include "common_ps_fxc.slang"

struct PS_INPUT
{
	float4 fragCoord	:	SV_Position;
	float4 fog			:	FOG;
	float4 texCoord0	:	TEXCOORD0;
	float4 color		:	COLOR;
};

DX9_SAMPLER( 0 ) Sampler2D BaseTextureSampler;

float4 main( PS_INPUT i ) : SV_Target
{
	float4 baseTex = tex2D( BaseTextureSampler, i.texCoord0.xy );	
	return dx9_output( FinalOutput( baseTex * float4( i.color.xyz, 1 ), 0, PIXEL_FOG_TYPE_NONE, TONEMAP_SCALE_NONE ), i.fragCoord, i.fog );
}
