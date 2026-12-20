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

struct MYHDR_PS_OUTPUT
{
	float4 color0 : SV_Target0;
	float4 color1 : SV_Target1;
};

MYHDR_PS_OUTPUT main( PS_INPUT i )
{
	float3 lowColor = GammaToLinear( tex2D( LowSampler, i.texCoord.xy ) ).xyz;
	float3 hiColor = GammaToLinear( tex2D( HiSampler, i.texCoord.xy ) ).xyz;

	float4 lowOut;
	lowOut.a = 1.0f;
	float4 hiOut;
	hiOut.a = 1.0f;

	float3 hdrColor = max( lowColor, hiColor * MAX_HDR_OVERBRIGHT );
	
	float fMax = max( hdrColor.b, max( hdrColor.r, hdrColor.g ) );

	float blendFactor = saturate( ( fMax - 0.9f ) * 10.0f );

	blendFactor = 1.0f;

	lowOut.rgb = LinearToGamma( lowColor * ( 1.0f - blendFactor ) );
	hiOut.rgb = LinearToGamma( hiColor * ( blendFactor ) );
	MYHDR_PS_OUTPUT output;
	// d3d9's alpha test and fog only look at the first target
	output.color0 = dx9_output( lowOut, i.fragCoord, i.fog );
	output.color1 = hiOut;
	return output;
}
