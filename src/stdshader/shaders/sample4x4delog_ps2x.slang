// STATIC: "CONVERT_TO_SRGB" "0..1"	[ps20b][= g_pHardwareConfig->NeedsShaderSRGBConversion()] [PC]
// STATIC: "CONVERT_TO_SRGB" "0..0"	[= 0] [XBOX]

// TARGETS: ps20 ps20b

#define HDRTYPE HDR_TYPE_NONE
#include "common_ps_fxc.slang"


DX9_SAMPLER( 0 ) Sampler2D TexSampler;

struct PS_INPUT
{
	float4 fragCoord				: SV_Position;
	float4 fog						: FOG;
	float4 coordTap0				: TEXCOORD0;
	float4 coordTap1				: TEXCOORD1;
	float4 coordTap2				: TEXCOORD2;
	float4 coordTap3				: TEXCOORD3;
};

#define AlphaConst c[0].x

float4 main( PS_INPUT i ) : SV_Target
{
	float3 s0, s1, s2, s3;

	// Sample 4 taps. We use the trick of sampling four taps with bilinear in order
	// to average 16 texels.
	s0 = tex2D( TexSampler, i.coordTap0.xy ).xyz;
	s1 = tex2D( TexSampler, i.coordTap1.xy ).xyz;
	s2 = tex2D( TexSampler, i.coordTap2.xy ).xyz;
	s3 = tex2D( TexSampler, i.coordTap3.xy ).xyz;
	float avglum=0.25*(s0.x+s1.x+s2.x+s3.x);
	float elum=exp(avglum);
	
	return dx9_output( FinalOutput( float4(elum,elum,elum,1), 0, PIXEL_FOG_TYPE_NONE, TONEMAP_SCALE_NONE ), i.fragCoord, i.fog );
}
