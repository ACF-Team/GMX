// STATIC: "CONVERT_TO_SRGB" "0..1"	[ps20b][= g_pHardwareConfig->NeedsShaderSRGBConversion()] [PC]
// STATIC: "CONVERT_TO_SRGB" "0..0"	[= 0] [XBOX]

// TARGETS: ps20 ps20b

#define HDRTYPE HDR_TYPE_NONE
#include "common_ps_fxc.slang"

DX9_SAMPLER( 0 ) Sampler2D FBSampler;
DX9_SAMPLER( 1 ) Sampler2D BlurSampler;

struct PS_INPUT
{
	float4 fragCoord			: SV_Position;
	float4 fog					: FOG;
	float4 texCoord				: TEXCOORD0;
};

float4 main( PS_INPUT i ) : SV_Target
{
	float4 fbSample = tex2D( FBSampler, i.texCoord.xy );
	float4 blurSample = tex2D( BlurSampler, i.texCoord.xy );

	float4 result = FinalOutput( float4( fbSample.rgb + blurSample.rgb * blurSample.a * MAX_HDR_OVERBRIGHT, 1.0f ), 0, PIXEL_FOG_TYPE_NONE, TONEMAP_SCALE_NONE );
	return dx9_output( result, i.fragCoord, i.fog );
}
