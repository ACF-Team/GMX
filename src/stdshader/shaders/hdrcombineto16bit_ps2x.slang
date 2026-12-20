// STATIC: "CONVERT_TO_SRGB" "0..1"	[ps20b][= g_pHardwareConfig->NeedsShaderSRGBConversion()] [PC]
// STATIC: "CONVERT_TO_SRGB" "0..0"	[= 0] [XBOX]

// TARGETS: ps20 ps20b

#define HDRTYPE HDR_TYPE_NONE
#include "common_ps_fxc.slang"

DX9_SAMPLER( 0 ) Sampler2D LowSampler;
DX9_SAMPLER( 1 ) Sampler2D HiSampler;

struct PS_INPUT
{
	float4 fragCoord				: SV_Position;
	float4 fog						: FOG;
	float4 texCoord : TEXCOORD0;
};

float4 main( PS_INPUT i ) : SV_Target
{
	float4 lowColor = tex2D( LowSampler, i.texCoord.xy );
	float3 hiColor = tex2D( HiSampler, i.texCoord.xy ).xyz;

	lowColor.rgb = GammaToLinear( lowColor.rgb );
	hiColor.rgb = GammaToLinear( hiColor.rgb );

	float4 result = float4( ( 1.0f / MAX_HDR_OVERBRIGHT ) * max( lowColor.xyz, hiColor.xyz * MAX_HDR_OVERBRIGHT ), lowColor.a );
	return dx9_output( FinalOutput( result, 0, PIXEL_FOG_TYPE_NONE, TONEMAP_SCALE_NONE ), i.fragCoord, i.fog );
}
