// STATIC: "CONVERT_TO_SRGB"		"0..1"	[ps20b][= g_pHardwareConfig->NeedsShaderSRGBConversion()] [PC]
// STATIC: "CONVERT_TO_SRGB"		"0..0"	[= 0] [XBOX]
// STATIC: "CUBEMAP"				"0..1"
// STATIC: "VERTEXCOLOR"			"0..1"
// STATIC: "ENVMAPMASK"				"0..1"
// STATIC: "BASEALPHAENVMAPMASK"	"0..1"
// STATIC: "HDRTYPE"				"0..2"
				   
// DYNAMIC: "HDRENABLED" "0..1"
// DYNAMIC: "PIXELFOGTYPE" "0..1"

// TARGETS: ps20 ps20b

// HDRFIXME: Need to make this work.

#define USE_32BIT_LIGHTMAPS_ON_360 //uncomment to use 32bit lightmaps, be sure to keep this in sync with the same #define in materialsystem/cmatlightmaps.cpp

#include "common_ps_fxc.slang"

// no SEAMLESS combo here, fxc took the header's #if SEAMLESS as 0
#define SEAMLESS 0
#include "common_lightmappedgeneric_fxc.slang"

#define g_EnvmapTint					c[0]
#define g_DiffuseModulation				c[1].xyz
#define g_EnvmapContrast				c[2].xyz
#define g_EnvmapSaturation				c[3].xyz
#define g_FresnelReflection				c[4]
#define g_EyePos						c[5].xyz
#define g_OverbrightFactor				c[6].xyz

#define g_FogParams						c[12]

// CENTROID: TEXCOORD2
	    
DX9_SAMPLER( 0 ) Sampler2D BaseTextureSampler;
DX9_SAMPLER( 1 ) Sampler2D LightmapSampler;
DX9_SAMPLER( 2 ) SamplerCube EnvmapSampler;
DX9_SAMPLER( 3 ) Sampler2D DetailSampler;
DX9_SAMPLER( 5 ) Sampler2D EnvmapMaskSampler;

DX9_SAMPLER( 6 ) SamplerCube NormalizeSampler;

struct PS_INPUT
{
	float4 fragCoord				: SV_Position;
	float4 fog						: FOG;
	float4 baseTexCoord				: TEXCOORD0;
	float4 detailTexCoord			: TEXCOORD1;
	centroid float4 lightmapTexCoord	: TEXCOORD2;
	float4 envmapMaskTexCoord		: TEXCOORD3;
	float4 worldPos_projPosZ		: TEXCOORD4;
	float4 worldSpaceNormal			: TEXCOORD5;
	float4 vertexColor				: COLOR;
	float4 fogFactorW				: COLOR1;
};

float4 main( PS_INPUT i ) : SV_Target
{
	bool bCubemap = CUBEMAP ? true : false;
	bool bVertexColor = VERTEXCOLOR ? true : false;
	bool bEnvmapMask = ENVMAPMASK ? true : false;
	bool bBaseAlphaEnvmapMask = BASEALPHAENVMAPMASK ? true : false;

	HALF4 baseColor = tex2D( BaseTextureSampler, i.baseTexCoord.xy );
	HALF4 detailColor = tex2D( DetailSampler, i.detailTexCoord.xy );

	HALF2 lightmapCoordinates = i.lightmapTexCoord.xy;
	HALF3 lightmapColor = LightMapSample( LightmapSampler, lightmapCoordinates );

	HALF3 specularFactor = 1.0f;
	if( bEnvmapMask )
	{
		specularFactor = tex2D( EnvmapMaskSampler, i.detailTexCoord.xy ).xyz;	
	}

	if( bBaseAlphaEnvmapMask )
	{
		specularFactor *= 1.0 - baseColor.a; // this blows!
	}

	HALF3 diffuseLighting = lightmapColor;
	diffuseLighting *= g_DiffuseModulation;
	diffuseLighting *= LIGHT_MAP_SCALE;

	HALF3 albedo = baseColor.xyz;
	HALF alpha = 1.0f;

	if( !bBaseAlphaEnvmapMask )
	{
		alpha *= baseColor.a;
	}

	albedo *= detailColor.xyz;
	alpha *= detailColor.a;

	// FIXME: seperate vertexcolor and vertexalpha?
	// vertex alpha is ignored if vertexcolor isn't set. . need to check other version.
	if( bVertexColor )
	{
		albedo *= i.vertexColor.xyz;
		alpha *= i.vertexColor.a; // not sure about this one
	}

	HALF3 specularLighting = HALF3( 0.0f, 0.0f, 0.0f );
	if( bCubemap )
	{
		float3 worldVertToEyeVector = g_EyePos - i.worldPos_projPosZ.xyz;
		worldVertToEyeVector = NormalizeWithCubemap( NormalizeSampler, worldVertToEyeVector );
		HALF3 reflectVect = CalcReflectionVectorUnnormalized( i.worldSpaceNormal.xyz, worldVertToEyeVector );

		// Calc Fresnel factor
		HALF3 worldSpaceNormal = NormalizeWithCubemap( NormalizeSampler, i.worldSpaceNormal.xyz );
		HALF fresnel = 1.0 - dot( worldSpaceNormal, worldVertToEyeVector );
		fresnel = dx_pow5( fresnel );
		fresnel = fresnel * g_FresnelReflection.b + g_FresnelReflection.a;
			 
		specularLighting = texCUBE( EnvmapSampler, reflectVect ).xyz;
		specularLighting *= specularFactor;

		specularLighting *= g_EnvmapTint.xyz;
		// HDR_TYPE_NONE isn't defined in the shader headers, fxc's #if took it as 0
		if ( HDRTYPE == 0 )
		{
			HALF3 specularLightingSquared = specularLighting * specularLighting;
			specularLighting = lerp( specularLighting, specularLightingSquared, g_EnvmapContrast );
			HALF3 greyScale = dot( specularLighting, HALF3( 0.299f, 0.587f, 0.114f ) );
			specularLighting = lerp( greyScale, specularLighting, g_EnvmapSaturation );
		}
		specularLighting *= fresnel;
	}

	// Do it somewhat unlit
	HALF3 result = albedo*(g_OverbrightFactor.z*diffuseLighting + g_OverbrightFactor.y) + specularLighting;
	
	float fogFactor = CalcPixelFogFactor( PIXELFOGTYPE, g_FogParams, g_EyePos.z, i.worldPos_projPosZ.z, i.worldPos_projPosZ.w );
	return dx9_output( FinalOutput( HALF4( result, alpha ), fogFactor, PIXELFOGTYPE, TONEMAP_SCALE_LINEAR ), i.fragCoord, i.fog );
}
