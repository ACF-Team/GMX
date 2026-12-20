// ------------------------------------------------------------------------------
// $cLight0Pos = world space light position
// $SHADER_SPECIFIC_CONST_1 = spotlight projection
// $SHADER_SPECIFIC_CONST_2 = spotlight projection
// $SHADER_SPECIFIC_CONST_3 = spotlight projection
// $SHADER_SPECIFIC_CONST_4 = spotlight projection
// $SHADER_SPECIFIC_CONST_5 = far z
// $SHADER_SPECIFIC_CONST_6 = eyeball origin
// $SHADER_SPECIFIC_CONST_7 = eyeball up * 0.5
// $SHADER_SPECIFIC_CONST_8 = iris projection U
// $SHADER_SPECIFIC_CONST_9 = iris projection V
// ------------------------------------------------------------------------------

//	DYNAMIC: "COMPRESSED_VERTS"		"0..1"
//	DYNAMIC: "SKINNING"				"0..1"
//	DYNAMIC: "DOWATERFOG"			"0..1"
//  DYNAMIC: "MORPHING"				"0..1" [vs30]

// TARGETS: vs20 vs30

#include "common_vs_fxc.slang"

static const bool g_bSkinning	= SKINNING ? true : false;
static const int g_FogType		= DOWATERFOG;

#define cLightPosition		c[SHADER_SPECIFIC_CONST_0]
#define cSpotlightProj1		c[SHADER_SPECIFIC_CONST_1]
#define cSpotlightProj2		c[SHADER_SPECIFIC_CONST_2]
#define cSpotlightProj3		c[SHADER_SPECIFIC_CONST_3]
#define cSpotlightProj4		c[SHADER_SPECIFIC_CONST_4]
#define cFlashlighAtten		c[SHADER_SPECIFIC_CONST_5] // const, linear, quadratic & farZ
#define cIrisProjectionU	c[SHADER_SPECIFIC_CONST_8]
#define cIrisProjectionV	c[SHADER_SPECIFIC_CONST_9]

#ifdef SHADER_MODEL_VS_3_0
// NOTE: cMorphTargetTextureDim.xy = target dimensions,
//		 cMorphTargetTextureDim.z = 4tuples/morph
#define cMorphTargetTextureDim	c[SHADER_SPECIFIC_CONST_10].xyz
#define cMorphSubrect			c[SHADER_SPECIFIC_CONST_11]

DX9_SAMPLER( 0 ) Sampler2D morphSampler;
#endif

struct VS_INPUT
{
	float4 vPos					: POSITION;			// Position
	float4 vBoneWeights			: BLENDWEIGHT;		// Skin weights
	float4 vBoneIndices			: BLENDINDICES;		// Skin indices
	float4 vNormal				: NORMAL;
	float4 vTexCoord0			: TEXCOORD0;		// Base (sclera) texture coordinates

	// Position and normal/tangent deltas
	float3 vPosFlex					: POSITION1;
	float3 vNormalFlex				: NORMAL1;
#ifdef SHADER_MODEL_VS_3_0
	float vVertexID					: POSITION2;
#endif
};

struct VS_OUTPUT
{
	float4 projPos				: SV_Position;		// Projection-space position
	float clip[8]				: SV_ClipDistance;
	float4 fog					: FOG;				// Fixed-function fog factor
	float4 spotTexCoord			: TEXCOORD0;		// Spotlight texture coordinates
	float4 baseTexCoord			: TEXCOORD1;		// Base texture coordinates
	float4 irisTexCoord			: TEXCOORD3;		// Iris texture coordinates
	float4 vertAtten			: TEXCOORD4;		// vertex attenuation
	float4 worldPos				: TEXCOORD5;
	float4 projPosXYZ			: TEXCOORD7;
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

	// Perform skinning
	float3 worldNormal, worldPos;
	SkinPositionAndNormal(
		g_bSkinning,
		vPosition, vNormal,
		v.vBoneWeights, v.vBoneIndices,
		worldPos, worldNormal );

	worldNormal = normalize( worldNormal );

	// Transform into projection space
	float4 projPos = mul( float4( worldPos, 1 ), cViewProj );
	o.projPos    = dx9_position( projPos, o.clip );
	o.projPosXYZ.xyz = projPos.xyz;
	o.worldPos.xyz   = worldPos.xyz;

	// Set fixed-function fog factor
	o.fog = CalcFog( worldPos, projPos.xyz, g_FogType );

	// Base texture coordinates
	o.baseTexCoord.xy = v.vTexCoord0.xy;

	// Spotlight texture coordinates
	o.spotTexCoord.x = dot( cSpotlightProj1, float4(worldPos, 1) );
	o.spotTexCoord.y = dot( cSpotlightProj2, float4(worldPos, 1) );
	o.spotTexCoord.z = dot( cSpotlightProj3, float4(worldPos, 1) );
	o.spotTexCoord.w = dot( cSpotlightProj4, float4(worldPos, 1) );

	// Compute vector to light
	float3 vWorldPosToLightVector = cLightPosition.xyz - worldPos;

	float3 vDistAtten = float3(1, 1, 1);
	vDistAtten.z = dot( vWorldPosToLightVector, vWorldPosToLightVector );		// distsquared
	vDistAtten.y = rsqrt( vDistAtten.z );										// 1 / dist

	float flDist = vDistAtten.z * vDistAtten.y;									// dist
	vDistAtten.z = 1.0f / vDistAtten.z;											// 1 / distsquared

	float fFarZ = cFlashlighAtten.w;

	float endFalloffFactor = RemapValClamped_01( flDist, fFarZ, 0.6 * fFarZ );
	o.vertAtten.xyz = endFalloffFactor * dot( vDistAtten, cFlashlighAtten.xyz );

	o.vertAtten.xyz *= dot( normalize( vWorldPosToLightVector ), worldNormal );

	o.irisTexCoord.x  = dot( cIrisProjectionU,  float4(worldPos, 1) );
	o.irisTexCoord.y  = dot( cIrisProjectionV,  float4(worldPos, 1) );

	return o;
}
