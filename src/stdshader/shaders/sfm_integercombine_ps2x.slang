// STATIC: "CONVERT_TO_SRGB" "0..1"	[ps20b][= g_pHardwareConfig->NeedsShaderSRGBConversion()] [PC]
// STATIC: "CONVERT_TO_SRGB" "0..0"	[= 0] [XBOX]
// TARGETS: ps20 ps20b

#define HDRTYPE HDR_TYPE_NONE
#include "common_ps_fxc.slang"

DX9_SAMPLER( 0 ) Sampler2D TexSampler0;
DX9_SAMPLER( 1 ) Sampler2D TexSampler1;

struct PS_INPUT
{
	float4 fragCoord	: SV_Position;
	float4 fog			: FOG;
	float4 tc0			: TEXCOORD0;
	float4 tc1			: TEXCOORD1;
};

#define bloomamount c[0]

float4 main( PS_INPUT i ) : SV_Target
{
	// Just sample the input textures
	float4 c0 = tex2D( TexSampler0, i.tc0.xy );
	float4 c1 = tex2D( TexSampler1, i.tc1.xy );

	// Add in bloom and return
	return dx9_output( FinalOutput( c0 + bloomamount.xxxx * c1, 0, PIXEL_FOG_TYPE_NONE, TONEMAP_SCALE_NONE ), i.fragCoord, i.fog );
}
