//	STATIC: "INTRO"					"0..1"

//	DYNAMIC: "COMPRESSED_VERTS"		"0..1"
//	DYNAMIC: "DOWATERFOG"			"0..1"
//	DYNAMIC: "SKINNING"				"0..1"
//  DYNAMIC: "MORPHING"				"0..1" [vs30]

// TARGETS: vs20 vs30

#include "vortwarp_vs20_helper.slang"

static const int g_FogType			= DOWATERFOG;
static const bool g_bSkinning		= SKINNING ? true : false;

#define cFlashlightPosition		c[SHADER_SPECIFIC_CONST_0]
#define cSpotlightProj1			c[SHADER_SPECIFIC_CONST_1]
#define cSpotlightProj2			c[SHADER_SPECIFIC_CONST_2]
#define cSpotlightProj3			c[SHADER_SPECIFIC_CONST_3]
#define cSpotlightProj4			c[SHADER_SPECIFIC_CONST_4]
#define cFlashlighAtten			c[SHADER_SPECIFIC_CONST_5] // const, linear, quadratic & farZ

#define cTeethLighting			c[SHADER_SPECIFIC_CONST_8]
#define const4					c[SHADER_SPECIFIC_CONST_9]
#define g_Time const4.w
#define modelOrigin const4.xyz

#ifdef SHADER_MODEL_VS_3_0
// NOTE: cMorphTargetTextureDim.xy = target dimensions,
//		 cMorphTargetTextureDim.z = 4tuples/morph
#define cMorphTargetTextureDim	c[SHADER_SPECIFIC_CONST_6].xyz
#define cMorphSubrect			c[SHADER_SPECIFIC_CONST_7]

DX9_SAMPLER( 0 ) Sampler2D morphSampler;
#endif


struct VS_INPUT
{
	// This is all of the stuff that we ever use.
	float4 vPos				: POSITION;
	float4 vBoneWeights		: BLENDWEIGHT;
	float4 vBoneIndices		: BLENDINDICES;
	float4 vNormal			: NORMAL;
	float2 vTexCoord0		: TEXCOORD0;

	// Position and normal/tangent deltas
	float3 vPosFlex			: POSITION1;
	float3 vNormalFlex		: NORMAL1;
#ifdef SHADER_MODEL_VS_3_0
	float vVertexID			: POSITION2;
#endif
};

struct VS_OUTPUT
{
	float4 projPos			: SV_Position;
	float clip[8]			: SV_ClipDistance;
	float4 fog				: FOG;
	float4 baseTexCoord		: TEXCOORD0;		// Base texture coordinates
	float4 spotTexCoord		: TEXCOORD1;		// Spotlight texture coordinates
	float4 vertAtten		: TEXCOORD2;		// Distance/spot attenuation
	float4 vProjPos			: TEXCOORD3;		// Projective space position
	float4 worldPos			: TEXCOORD4;		// Necessary for pixel fog
};


float RemapValClamped_01( float val, float A, float B )
{
	float cVal = (val - A) / (B - A);
	cVal = saturate( cVal );
	return cVal;
}

VS_OUTPUT main( const VS_INPUT v )
{
	VS_OUTPUT o = ( VS_OUTPUT )0;

	float4 vPosition = v.vPos;
	float3 vNormal;
	DecompressVertex_Normal( v.vNormal, vNormal );

#ifdef SHADER_MODEL_VS_3_0
	if ( MORPHING )
		ApplyMorph( morphSampler, cMorphTargetTextureDim, cMorphSubrect, v.vVertexID, float3( 0, 0, 0 ), vPosition.xyz, vNormal );
	else
#endif
		ApplyMorph( v.vPosFlex, v.vNormalFlex, vPosition.xyz, vNormal );

	// Normalize the flexed normal
	vNormal.xyz = normalize( vNormal.xyz );

	// Transform the position
	float3 worldPos, worldNormal;
	SkinPositionAndNormal( g_bSkinning, vPosition, vNormal, v.vBoneWeights, v.vBoneIndices, worldPos, worldNormal );

	if ( INTRO )
	{
		float3 dummy = float3( 0.0f, 0.0f, 0.0f );
		WorldSpaceVertexProcess( g_Time, modelOrigin, worldPos, worldNormal, dummy, dummy );
	}

	// Transform into projection space
	float4 projPos = mul( float4( worldPos, 1 ), cViewProj );
	o.projPos = dx9_position( projPos, o.clip );
	o.worldPos.xyz = worldPos.xyz;
	o.vProjPos = projPos;
	// Set fixed-function fog factor
	o.fog = CalcFog( worldPos, projPos.xyz, g_FogType );
	// Spotlight texture coordinates
	o.spotTexCoord.x = dot( cSpotlightProj1, float4(worldPos, 1) );
	o.spotTexCoord.y = dot( cSpotlightProj2, float4(worldPos, 1) );
	o.spotTexCoord.z = dot( cSpotlightProj3, float4(worldPos, 1) );
	o.spotTexCoord.w = dot( cSpotlightProj4, float4(worldPos, 1) );

	// Compute vector to light
	float3 vWorldPosToLightVector = cFlashlightPosition.xyz - worldPos;

	float3 vDistAtten = float3(1, 1, 1);
	vDistAtten.z = dot( vWorldPosToLightVector, vWorldPosToLightVector );
	vDistAtten.y = rsqrt( vDistAtten.z );

	float flDist = vDistAtten.z * vDistAtten.y;	// Distance to light
	vDistAtten.z = 1.0f / vDistAtten.z;			// 1 / distsquared

	float fFarZ = cFlashlighAtten.w;

	float NdotL = saturate( dot( worldNormal, normalize( vWorldPosToLightVector ) ) );

	float endFalloffFactor = RemapValClamped_01( flDist, fFarZ, 0.6 * fFarZ );
	o.vertAtten.xyz = endFalloffFactor * dot( vDistAtten, cFlashlighAtten.xyz );

	// Final attenuation from flashlight only...
	float linearAtten = NdotL * dot( vDistAtten, cFlashlighAtten.xyz ) * endFalloffFactor;

	// Forward vector
	float3 vForward = cTeethLighting.xyz;
	float fIllumFactor = cTeethLighting.w;

	// Modulate flashlight by mouth darkening
	o.vertAtten.xyz = linearAtten * fIllumFactor * saturate( dot( worldNormal, vForward ) );

	o.baseTexCoord.xy = v.vTexCoord0;

	return o;
}
