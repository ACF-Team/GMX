// GMod's own (JellyFish), no source. Written from its compiled shader.
// STATIC: "CUBEMAP"				"0..1"
// STATIC: "HDRCUBEMAP"				"0..1"
// DYNAMIC: "PIXELFOGTYPE"			"0..1"
// SKIP: $HDRCUBEMAP && !$CUBEMAP
// TARGETS: ps20b

#include "common_ps_fxc.slang"
#include "shader_constant_register_map.slang"

#define g_EnvmapTint				c[2].xyz
#define g_EyePos_SpecExponent		c[PSREG_EYEPOS_SPEC_EXPONENT]
#define g_FogParams					c[PSREG_FOG_PARAMS]

DX9_SAMPLER( 0 ) Sampler2D GradientTextureSampler;
DX9_SAMPLER( 1 ) Sampler2D BaseTextureSampler;
DX9_SAMPLER( 2 ) SamplerCube EnvmapSampler;

struct PS_INPUT
{
	float4 fragCoord				: SV_Position;
	float4 fog						: FOG;

	float4 gradientTexCoord			: TEXCOORD0;
	float4 baseTexCoord				: TEXCOORD1;
	float4 worldPos_ProjPosZ		: TEXCOORD2;
	float4 worldVertToEyeVector		: TEXCOORD3;
	float4 worldSpaceNormal			: TEXCOORD4;
};

float4 main( PS_INPUT i ) : SV_Target
{
	float4 result = tex2D( GradientTextureSampler, i.gradientTexCoord.xy ) + tex2D( BaseTextureSampler, i.baseTexCoord.xy );

	if ( CUBEMAP )
	{
		float3 reflectVect = CalcReflectionVectorUnnormalized( i.worldSpaceNormal.xyz, i.worldVertToEyeVector.xyz );
		float3 envmap = texCUBE( EnvmapSampler, reflectVect ).rgb;
		if ( HDRCUBEMAP )
			envmap = pow( envmap * ENV_MAP_SCALE * pow( g_EnvmapTint, 2.2 ), 0.454545468 );
		else
			envmap = envmap * g_EnvmapTint;
		result.rgb += envmap;
	}

	float fogFactor = CalcPixelFogFactor( PIXELFOGTYPE, g_FogParams, g_EyePos_SpecExponent.z, i.worldPos_ProjPosZ.z, i.worldPos_ProjPosZ.w );
	return dx9_output( FinalOutput( result, fogFactor, PIXELFOGTYPE, TONEMAP_SCALE_LINEAR ), i.fragCoord, i.fog );
}
