// DYNAMIC: "PIXELFOGTYPE"				"0..1"

// STATIC: "CONVERT_TO_SRGB" "0..1"	[ps20b][= g_pHardwareConfig->NeedsShaderSRGBConversion()] [PC]
// STATIC: "CONVERT_TO_SRGB" "0..0"	[= 0] [XBOX]

// TARGETS: ps20 ps20b

#include "common_ps_fxc.slang"
#include "shader_constant_register_map.slang"

#define g_FogParams					c[PSREG_FOG_PARAMS]
#define g_EyePos_SpecExponent		c[PSREG_EYEPOS_SPEC_EXPONENT]

DX9_SAMPLER( 0 ) Sampler2D YTextureSampler;
DX9_SAMPLER( 1 ) Sampler2D cRTextureSampler;
DX9_SAMPLER( 2 ) Sampler2D cBTextureSampler;
//sampler ATextureSampler		: register( s3 );

struct PS_INPUT
{
	float4 fragCoord					: SV_Position;
	float4 fog							: FOG;
	float4 baseTexCoord					: TEXCOORD0;
	float4 worldPos_projPosZ			: TEXCOORD1;
	float4 fogFactorW					: COLOR1;
};

float4 main( PS_INPUT i ) : SV_Target
{
	float y, cR, cB;
	y = tex2D( YTextureSampler, i.baseTexCoord.xy ).x;
	cR = tex2D( cRTextureSampler, i.baseTexCoord.xy ).x;
	cB = tex2D( cBTextureSampler, i.baseTexCoord.xy ).x;
//	half a = tex2D( ATextureSampler, i.baseTexCoord.xy );
	
	// c is the constant registers here
	HALF4 yuv;
	yuv = float4( y, cR, cB, 1.0f );

	float4 tor = float4( 1.164123535f,  1.595794678f,  0.0f,         -0.87065506f );
	float4 tog = float4( 1.164123535f, -0.813476563f, -0.391448975f,  0.529705048f );
	float4 tob = float4( 1.164123535f,  0.0f,          2.017822266f, -1.081668854f );

	HALF4 rgba;
	
	rgba.r = dot( yuv, tor );
	rgba.g = dot( yuv, tog );
	rgba.b = dot( yuv, tob );
	rgba.a = 1.0f;

	float fogFactor = CalcPixelFogFactor( PIXELFOGTYPE, g_FogParams, g_EyePos_SpecExponent.z, i.worldPos_projPosZ.z, i.worldPos_projPosZ.w );
	float4 result = FinalOutput( rgba, fogFactor, PIXELFOGTYPE, TONEMAP_SCALE_NONE );

	return dx9_output( result.rgba, i.fragCoord, i.fog );
}
