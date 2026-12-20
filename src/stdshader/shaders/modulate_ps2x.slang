// DYNAMIC: "PIXELFOGTYPE"				"0..1"
// DYNAMIC: "WRITE_DEPTH_TO_DESTALPHA"	"0..1" [ps20b] [PC]
// DYNAMIC: "WRITE_DEPTH_TO_DESTALPHA"	"0..0" [ps20b] [XBOX]

// STATIC: "CONVERT_TO_SRGB"			"0..1"	[ps20b][= g_pHardwareConfig->NeedsShaderSRGBConversion()] [PC]
// STATIC: "CONVERT_TO_SRGB"			"0..0"	[= 0] [XBOX]

// TARGETS: ps20 ps20b

// ps20 has no WRITE_DEPTH_TO_DESTALPHA combo, the generator defines it as 0 there

#include "common_ps_fxc.slang"
#include "shader_constant_register_map.slang"

DX9_SAMPLER( 0 ) Sampler2D BaseTextureSampler;

#define g_WhiteGrayMix			c[0]
#define g_FogParams				c[PSREG_FOG_PARAMS]
#define g_EyePos_SpecExponent	c[PSREG_EYEPOS_SPEC_EXPONENT]

struct PS_INPUT
{
	float4 fragCoord	: SV_Position;
	float4 fog			: FOG;
	float4 vTexCoord0	: TEXCOORD0;
	float4 vColor		: COLOR0;
	
	float4 worldPos_projPosZ		: TEXCOORD7;		// Necessary for pixel fog
};

float4 main( PS_INPUT i ) : SV_Target
{
	float4 textureColor = tex2D( BaseTextureSampler, i.vTexCoord0.xy );

	float4 resultColor = saturate( textureColor * i.vColor );
	resultColor.rgb = lerp( g_WhiteGrayMix.rgb, resultColor.rgb, resultColor.a );

	float fogFactor = CalcPixelFogFactor( PIXELFOGTYPE, g_FogParams, g_EyePos_SpecExponent.z, i.worldPos_projPosZ.z, i.worldPos_projPosZ.w );
	return dx9_output( FinalOutput( resultColor, fogFactor, PIXELFOGTYPE, TONEMAP_SCALE_NONE, (WRITE_DEPTH_TO_DESTALPHA != 0), i.worldPos_projPosZ.w ), i.fragCoord, i.fog );
}
