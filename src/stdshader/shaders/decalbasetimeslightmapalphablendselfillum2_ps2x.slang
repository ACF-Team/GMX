// DYNAMIC: "PIXELFOGTYPE"		"0..1"

// STATIC: "CONVERT_TO_SRGB"	"0..1"	[ps20b][= g_pHardwareConfig->NeedsShaderSRGBConversion()] [PC]
// STATIC: "CONVERT_TO_SRGB"	"0..0"	[= 0] [XBOX]

// TARGETS: ps20 ps20b

#include "shader_constant_register_map.slang"
#include "common_ps_fxc.slang"

DX9_SAMPLER( 0 ) Sampler2D BaseTextureSampler;

#define g_FogParams				c[PSREG_FOG_PARAMS]
#define g_EyePos_SpecExponent	c[PSREG_EYEPOS_SPEC_EXPONENT]

struct PS_INPUT
{
	float4 fragCoord	: SV_Position;
	float4 fog			: FOG;
	float4 vTexCoord0	: TEXCOORD0;
	float4 worldPos_projPosZ		: TEXCOORD4;		// Necessary for pixel fog
};

float4 main( PS_INPUT i ) : SV_Target
{
	HALF4 result = tex2D( BaseTextureSampler, i.vTexCoord0.xy );
	
	float fogFactor = CalcPixelFogFactor( PIXELFOGTYPE, g_FogParams, g_EyePos_SpecExponent.z, i.worldPos_projPosZ.z, i.worldPos_projPosZ.w );
	return dx9_output( FinalOutput( result, fogFactor, PIXELFOGTYPE, TONEMAP_SCALE_LINEAR ), i.fragCoord, i.fog );
}
