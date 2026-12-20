// STATIC: "CONVERT_TO_SRGB"				"0..1"	[ps20b][= g_pHardwareConfig->NeedsShaderSRGBConversion()] [PC]
// STATIC: "CONVERT_TO_SRGB"				"0..1"	[ps30][= g_pHardwareConfig->NeedsShaderSRGBConversion()] [PC]
// STATIC: "CONVERT_TO_SRGB"				"0..0"	[= 0] [XBOX]

// DYNAMIC: "PIXELFOGTYPE"					"0..1"
// DYNAMIC: "WRITE_DEPTH_TO_DESTALPHA"		"0..1"	[ps20b] [PC]
// DYNAMIC: "WRITE_DEPTH_TO_DESTALPHA"		"0..0"	[ps20b] [XBOX]
// DYNAMIC: "WRITE_DEPTH_TO_DESTALPHA"		"0..1"	[ps30]

// TARGETS: ps20 ps20b ps30

// the generator defines it as 0 on ps20 already
#if defined( SHADER_MODEL_PS_2_0 ) && !defined( WRITE_DEPTH_TO_DESTALPHA )
#	define WRITE_DEPTH_TO_DESTALPHA 0
#endif

#include "common_ps_fxc.slang"
#include "shader_constant_register_map.slang"

DX9_SAMPLER( 0 ) Sampler2D BaseTextureSampler;

#define g_FogParams				c[PSREG_FOG_PARAMS]
#define g_EyePos_SpecExponent	c[PSREG_EYEPOS_SPEC_EXPONENT]

struct PS_INPUT
{
	float4 fragCoord				: SV_Position;
	float4 fog						: FOG;

	float4 baseTexCoord				: TEXCOORD0;
	float4 vertAtten				: TEXCOORD1;

	float4 worldPos_projPosZ		: TEXCOORD7;		// Necessary for pixel fog
};

float4 main( PS_INPUT i ) : SV_Target
{
	float4 baseSample = tex2D( BaseTextureSampler, i.baseTexCoord.xy );

	float4 result;
	result.xyz = baseSample.xyz * i.vertAtten.xyz;
	result.a = baseSample.a;


	float fogFactor = CalcPixelFogFactor( PIXELFOGTYPE, g_FogParams, g_EyePos_SpecExponent.z, i.worldPos_projPosZ.z, i.worldPos_projPosZ.w );
	return dx9_output( FinalOutput( result, fogFactor, PIXELFOGTYPE, TONEMAP_SCALE_LINEAR, (WRITE_DEPTH_TO_DESTALPHA != 0), i.worldPos_projPosZ.w ), i.fragCoord, i.fog );
}
