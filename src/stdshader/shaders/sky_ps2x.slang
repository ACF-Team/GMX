// HDRFIXME: Make this work with nonHDR
// STATIC: "CONVERT_TO_SRGB"			"0..1"	[ps20b][= g_pHardwareConfig->NeedsShaderSRGBConversion()] [PC]
// STATIC: "CONVERT_TO_SRGB"			"0..0"	[= 0] [XBOX]
// DYNAMIC: "WRITE_DEPTH_TO_DESTALPHA"	"0..1"	[ps20b] [PC]
// DYNAMIC: "WRITE_DEPTH_TO_DESTALPHA"	"0..0"	[ps20b] [XBOX]

// TARGETS: ps20 ps20b

#include "common_ps_fxc.slang"

// ps20 has no WRITE_DEPTH_TO_DESTALPHA combo, the generator defines it as 0 there

DX9_SAMPLER( 0 ) Sampler2D BaseTextureSampler;
#define InputScale c[0]

struct PS_INPUT
{
	float4 fragCoord		: SV_Position;
	float4 fog				: FOG;
	float4 baseTexCoord		: TEXCOORD0;
};

float4 main( PS_INPUT i ) : SV_Target
{
	HALF4 color = tex2D( BaseTextureSampler, i.baseTexCoord.xy );
	color.rgb *= InputScale.rgb;
	
	// This is never fogged.
	return dx9_output( FinalOutput( color, 0, PIXEL_FOG_TYPE_NONE, TONEMAP_SCALE_LINEAR, WRITE_DEPTH_TO_DESTALPHA != 0, 1e20 ), i.fragCoord, i.fog ); //when writing depth to dest alpha, write a value guaranteed to saturate
}
