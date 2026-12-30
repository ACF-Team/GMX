// STATIC: "CONVERT_TO_SRGB"			"0..1"	[ps20b][= g_pHardwareConfig->NeedsShaderSRGBConversion()] [PC]
// STATIC: "CONVERT_TO_SRGB"			"0..1"	[ps30][= g_pHardwareConfig->NeedsShaderSRGBConversion()] [PC]
// STATIC: "CONVERT_TO_SRGB"			"0..0"	[= 0] [XBOX]

// DYNAMIC: "PIXELFOGTYPE"				"0..1"
// DYNAMIC: "NUM_LIGHTS"				"0..2"	[ps20]
// DYNAMIC: "NUM_LIGHTS"				"0..4"	[ps20b]
// DYNAMIC: "NUM_LIGHTS"				"0..4"	[ps30]
// DYNAMIC: "AMBIENT_LIGHT"				"0..1"
// DYNAMIC: "WRITE_DEPTH_TO_DESTALPHA"	"0..1"	[ps20b] [PC]
// DYNAMIC: "WRITE_DEPTH_TO_DESTALPHA"	"0..0"	[ps20b] [XBOX]
// DYNAMIC: "WRITE_DEPTH_TO_DESTALPHA"	"0..1"	[ps30]

// TARGETS: ps20 ps20b ps30

#if defined( SHADER_MODEL_PS_2_0 ) && !defined( WRITE_DEPTH_TO_DESTALPHA )
#	define WRITE_DEPTH_TO_DESTALPHA 0
#endif

#include "common_vertexlitgeneric_dx9.slang"
#include "shader_constant_register_map.slang"
#include "gmx_sun.slang"
#include "gmx_lamps.slang"

#define g_FogParams					c[PSREG_FOG_PARAMS]
#define g_EyePos_SpecExponent		c[PSREG_EYEPOS_SPEC_EXPONENT]

DX9_SAMPLER( 0 ) Sampler2D BaseTextureSampler;
DX9_SAMPLER( 1 ) Sampler2D BumpTextureSampler;
DX9_SAMPLER( 2 ) SamplerCube NormalizeSampler;

struct PS_INPUT
{
	float4 fragCoord						: SV_Position;
	float4 fog								: FOG;

	float4 baseTexCoord						: TEXCOORD0;
	float4 worldVertToEyeVector_Darkening	: TEXCOORD1;
	float4 tangentSpaceTranspose0			: TEXCOORD2;
	float4 tangentSpaceTranspose1			: TEXCOORD3;
	float4 tangentSpaceTranspose2			: TEXCOORD4;
	float4 worldPos_projPosZ				: TEXCOORD5;
	float4 lightAtten01						: TEXCOORD6;
	float4 lightAtten23						: TEXCOORD7;
};



#if ((defined(SHADER_MODEL_PS_2_B) || defined(SHADER_MODEL_PS_3_0)))

#define worldVertToEyeVector i.worldVertToEyeVector_Darkening.xyz
#define fDarkening i.worldVertToEyeVector_Darkening.w

#endif



float4 main( PS_INPUT i ) : SV_Target
{
	// cAmbientCube[6] : register( PSREG_AMBIENT_CUBE ), cLightInfo[3] : register( PSREG_LIGHT_INFO_ARRAY )
	float3 cAmbientCube[6] = { c[PSREG_AMBIENT_CUBE].xyz, c[PSREG_AMBIENT_CUBE + 1].xyz, c[PSREG_AMBIENT_CUBE + 2].xyz,
		c[PSREG_AMBIENT_CUBE + 3].xyz, c[PSREG_AMBIENT_CUBE + 4].xyz, c[PSREG_AMBIENT_CUBE + 5].xyz };
	PixelShaderLightInfo cLightInfo[3] = { { c[PSREG_LIGHT_INFO_ARRAY], c[PSREG_LIGHT_INFO_ARRAY + 1] },
		{ c[PSREG_LIGHT_INFO_ARRAY + 2], c[PSREG_LIGHT_INFO_ARRAY + 3] }, { c[PSREG_LIGHT_INFO_ARRAY + 4], c[PSREG_LIGHT_INFO_ARRAY + 5] } };

	bool bAmbientLight = AMBIENT_LIGHT ? true : false;
	int nNumLights = NUM_LIGHTS;

	float4 vLightAtten = float4( i.lightAtten01.xy, i.lightAtten23.xy );
	float4 baseSample = tex2D( BaseTextureSampler, i.baseTexCoord.xy );

	float3 worldSpaceNormal, tangentSpaceNormal = float3(0, 0, 1);
	float fSpecExp = g_EyePos_SpecExponent.w;

	float4 normalTexel = tex2D( BumpTextureSampler, i.baseTexCoord.xy );
	tangentSpaceNormal = 2.0f * normalTexel.xyz - 1.0f;
	worldSpaceNormal = normalize( mul( float3x3( i.tangentSpaceTranspose0.xyz, i.tangentSpaceTranspose1.xyz, i.tangentSpaceTranspose2.xyz ), tangentSpaceNormal ) );

	// If the exponent passed in as a constant is zero, use the value from the map as the exponent
	if ( fSpecExp == 0 )
		fSpecExp = 1.0f * ( 1.0f - normalTexel.w ) + 150.0f * normalTexel.w;

	// Summation of diffuse illumination from all local lights
	// the light warp sampler is NormalizeSampler in Valve's, unused with no warp
	float3 diffuseLighting = PixelShaderDoLighting(	i.worldPos_projPosZ.xyz, worldSpaceNormal,
													float3( 0.0f, 0.0f, 0.0f ), false,
													bAmbientLight, vLightAtten,
													cAmbientCube, NormalizeSampler, nNumLights, cLightInfo, true,
													false, 0, false, BaseTextureSampler );
	diffuseLighting += GmxSunModelLight( i.worldPos_projPosZ.xyz, g_EyePos_SpecExponent.xyz, dot( worldSpaceNormal, gmx_sunDirection.xyz ) ) *
		DiffuseTerm( true, worldSpaceNormal, gmx_sunDirection.xyz, false, 0, false, BaseTextureSampler );
	if ( GMX_LAMPS != 0 )
		diffuseLighting += GmxLampModelLight( i.worldPos_projPosZ.xyz, worldSpaceNormal, i.worldPos_projPosZ.w, i.fragCoord.xy );

#if ((defined(SHADER_MODEL_PS_2_B) || defined(SHADER_MODEL_PS_3_0)))

	float3 vDummy, specularLighting;

	// Summation of specular from all local lights
	PixelShaderDoSpecularLighting( i.worldPos_projPosZ.xyz, worldSpaceNormal, fSpecExp, normalize(worldVertToEyeVector),
								   vLightAtten, nNumLights, cLightInfo,
								   false, 1.0f, false, BaseTextureSampler, 1.0f, false, 1.0f,

								   // Outputs
								   specularLighting, vDummy );

	// Specular plus diffuse, all darkened as a function of mouth openness
	float3 result = (specularLighting * baseSample.a + baseSample.rgb * diffuseLighting) * fDarkening;

#else
	float3 result = baseSample.rgb * diffuseLighting * i.worldVertToEyeVector_Darkening.w;
#endif

	float fogFactor = CalcPixelFogFactor( PIXELFOGTYPE, g_FogParams, g_EyePos_SpecExponent.z, i.worldPos_projPosZ.z, i.worldPos_projPosZ.w );
	return dx9_output( FinalOutput( float4(result, 1.0f), fogFactor, PIXELFOGTYPE, TONEMAP_SCALE_LINEAR, (WRITE_DEPTH_TO_DESTALPHA != 0), i.worldPos_projPosZ.w ), i.fragCoord, i.fog );
}
