// STATIC: "CONVERT_TO_SRGB"	"0..1"	[ps20b][= g_pHardwareConfig->NeedsShaderSRGBConversion()] [PC]
// STATIC: "CONVERT_TO_SRGB"	"0..0"	[= 0] [XBOX]
// STATIC: "MRTINDEX"			"0..1"
// TARGETS: ps20 ps20b

#define HDRTYPE HDR_TYPE_NONE
#include "common_ps_fxc.slang"

struct PS_INPUT
{
	float4 fragCoord			: SV_Position;
	float4 fog					: FOG;
	float4 baseTexCoord			: TEXCOORD0;
};

DX9_SAMPLER( 0 ) Sampler2D BaseTextureSampler1;
DX9_SAMPLER( 1 ) Sampler2D BaseTextureSampler2;

float4 main( PS_INPUT i ) : SV_Target
{
	float4 result;
	if ( MRTINDEX == 0 )
		result = tex2D( BaseTextureSampler1, i.baseTexCoord.xy );
	else
		result = tex2D( BaseTextureSampler2, i.baseTexCoord.xy );

	return dx9_output( FinalOutput( result, 0, PIXEL_FOG_TYPE_NONE, TONEMAP_SCALE_NONE ), i.fragCoord, i.fog );
}
