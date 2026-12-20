// DYNAMIC: "PIXELFOGTYPE"		"0..1"

// STATIC: "CONVERT_TO_SRGB"	"0..1"	[ps20b][= g_pHardwareConfig->NeedsShaderSRGBConversion()] [PC]
// STATIC: "CONVERT_TO_SRGB"	"0..0"	[= 0] [XBOX]

// TARGETS: ps20 ps20b

#include "common_ps_fxc.slang"
#include "shader_constant_register_map.slang"

DX9_SAMPLER( 0 ) Sampler2D BaseTextureSampler;
DX9_SAMPLER( 1 ) Sampler2D LightMap0Sampler;
DX9_SAMPLER( 2 ) Sampler2D LightMap1Sampler;
DX9_SAMPLER( 3 ) Sampler2D LightMap2Sampler;

#define g_LightMap0Color		c[0]
#define g_LightMap1Color		c[1]
#define g_LightMap2Color		c[2]
#define g_ModulationColor		c[3]

#define g_FogParams				c[PSREG_FOG_PARAMS]
#define g_EyePos_SpecExponent	c[PSREG_EYEPOS_SPEC_EXPONENT]


struct PS_INPUT
{
	float4 fragCoord	: SV_Position;
	float4 fog			: FOG;
	float4 vTexCoord0	: TEXCOORD0;
	float4 vTexCoord1	: TEXCOORD1;
	float4 vTexCoord2	: TEXCOORD2;
	float4 vTexCoord3	: TEXCOORD3;
	float4 worldPos_projPosZ		: TEXCOORD4;		// Necessary for pixel fog

	float4 vColor : COLOR0;
};

float4 main( PS_INPUT i ) : SV_Target
{
	float4 resultColor;
	
	// output = lightmapColor[0] * ( ( N dot basis[0] )^2 ) + 
	//	       lightmapColor[1] * ( ( N dot basis[1] )^2 ) +
	//	       lightmapColor[2] * ( ( N dot basis[2] )^2 ) +
	resultColor = tex2D( LightMap0Sampler, i.vTexCoord1.xy ) * g_LightMap0Color;
	resultColor = (tex2D( LightMap1Sampler, i.vTexCoord2.xy ) * g_LightMap1Color) + resultColor;
	resultColor = (tex2D( LightMap2Sampler, i.vTexCoord3.xy ) * g_LightMap2Color) + resultColor;
	
	// Modulate by decal texture
	float4 decalColor = tex2D( BaseTextureSampler, i.vTexCoord0.xy );
	resultColor.rgb = resultColor.rgb * decalColor.rgb;
	resultColor.a = decalColor.a;
	
	// Modulate by constant color
	resultColor = resultColor * g_ModulationColor;
	
	// Modulate by per-vertex factor
	resultColor = resultColor * i.vColor;
	
	float fogFactor = CalcPixelFogFactor( PIXELFOGTYPE, g_FogParams, g_EyePos_SpecExponent.z, i.worldPos_projPosZ.z, i.worldPos_projPosZ.w );
	return dx9_output( FinalOutput( resultColor, fogFactor, PIXELFOGTYPE, TONEMAP_SCALE_LINEAR ), i.fragCoord, i.fog );
}
