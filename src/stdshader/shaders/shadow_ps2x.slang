// DYNAMIC: "PIXELFOGTYPE"		"0..1"

// STATIC: "CONVERT_TO_SRGB"	"0..1"	[ps20b][= g_pHardwareConfig->NeedsShaderSRGBConversion()] [PC]
// STATIC: "CONVERT_TO_SRGB"	"0..0"	[= 0] [XBOX]

// TARGETS: ps20 ps20b

#define HDRTYPE HDR_TYPE_NONE
#include "common_ps_fxc.slang"

#define g_ShadowColor	c[1]
#define g_EyePos		c[2].xyz
#define g_FogParams		c[3]

DX9_SAMPLER( 0 ) Sampler2D ShadowSampler;

// CENTROID: TEXCOORD0
// CENTROID: TEXCOORD1
// CENTROID: TEXCOORD2
// CENTROID: TEXCOORD3
// CENTROID: TEXCOORD4
struct PS_INPUT
{
	float4 fragCoord				: SV_Position;
	float4 fog						: FOG;
	centroid float4 texCoord0		: TEXCOORD0;
	centroid float4 texCoord1		: TEXCOORD1;
	centroid float4 texCoord2		: TEXCOORD2;
	centroid float4 texCoord3		: TEXCOORD3;
	centroid float4 texCoord4		: TEXCOORD4;
	float4 worldPos_projPosZ		: TEXCOORD5;
	float4 shadowColor				: COLOR0;
	float4 fogFactorW				: COLOR1;
};

float4 main( PS_INPUT i ) : SV_Target
{
	HALF4 samples[5];
	samples[0] = tex2D( ShadowSampler, i.texCoord0.xy );
	samples[1] = tex2D( ShadowSampler, i.texCoord1.xy );
	samples[2] = tex2D( ShadowSampler, i.texCoord2.xy );
	samples[3] = tex2D( ShadowSampler, i.texCoord3.xy );
	samples[4] = tex2D( ShadowSampler, i.texCoord4.xy );

	// Interpolate between a bunch of jittered shadow samples.
	HALF shadowCoverage = (samples[0].a + samples[1].a + samples[2].a + samples[3].a + samples[4].a) * 0.2;

	// To accomplish shadow fading, subtract vertex alpha from texture alpha
	shadowCoverage = saturate( shadowCoverage - i.shadowColor.a );
		
	// Blend between white and the constant color...
	// return lerp( 1.0-shadowCoverage, 1.0, g_ShadowColor );  
	
	// this is equivalent, and saves an instruction
	HALF4 result = shadowCoverage*g_ShadowColor - shadowCoverage;
	result = 1.0 + result;

	float alpha = 1.0f;

	float fogFactor = CalcPixelFogFactor( PIXELFOGTYPE, g_FogParams, g_EyePos.z, i.worldPos_projPosZ.z, i.worldPos_projPosZ.w );
	
	// Apply fog here to compensate for our srcColor*dstColor alpha blend into already fogged pixels
	result.rgb = 1.0f - ( ( 1.0f - result.rgb ) * dx_pow4( 1.0f - fogFactor ) );

	// Call FinalOutput without fog!
	return dx9_output( FinalOutput( float4( result.rgb, alpha ), fogFactor, PIXEL_FOG_TYPE_NONE, TONEMAP_SCALE_NONE ), i.fragCoord, i.fog );
}
