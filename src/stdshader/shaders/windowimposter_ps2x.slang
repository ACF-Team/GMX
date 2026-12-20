// DYNAMIC: "PIXELFOGTYPE"		"0..1"

// STATIC: "CONVERT_TO_SRGB"	"0..1"	[ps20b][= g_pHardwareConfig->NeedsShaderSRGBConversion()] [PC]
// STATIC: "CONVERT_TO_SRGB"	"0..0"	[= 0] [XBOX]

// TARGETS: ps20 ps20b

#include "common_ps_fxc.slang"
#include "shader_constant_register_map.slang"

DX9_SAMPLER( 0 ) SamplerCube EnvmapSampler;

#define g_FogParams				c[PSREG_FOG_PARAMS]
#define g_EyePos_SpecExponent	c[PSREG_EYEPOS_SPEC_EXPONENT]

struct PS_INPUT
{
	float4 fragCoord				: SV_Position;
	float4 fog						: FOG;
	float4 eyeToVertVector			: TEXCOORD0;
	float4 vertexColor				: COLOR;
	
	float4 worldPos_projPosZ		: TEXCOORD7;		// Necessary for pixel fog
};

float4 main( PS_INPUT i ) : SV_Target
{
	HALF4 color;
	color.xyz = ENV_MAP_SCALE * texCUBE( EnvmapSampler, i.eyeToVertVector.xyz ).xyz;
	color.a = 1.0f;
	color *= i.vertexColor;
	
	float fogFactor = CalcPixelFogFactor( PIXELFOGTYPE, g_FogParams, g_EyePos_SpecExponent.z, i.worldPos_projPosZ.z, i.worldPos_projPosZ.w );
	return dx9_output( FinalOutput( color, fogFactor, PIXELFOGTYPE, TONEMAP_SCALE_LINEAR ), i.fragCoord, i.fog );
}
