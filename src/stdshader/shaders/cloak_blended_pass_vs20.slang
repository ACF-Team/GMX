// STATIC: "BUMPMAP"					"0..1"

// DYNAMIC: "COMPRESSED_VERTS"			"0..1"
// DYNAMIC: "SKINNING"					"0..1"
// DYNAMIC: "MORPHING"					"0..1" [vs30]

// TARGETS: vs20 vs30

// Includes
#include "common_vs_fxc.slang"

// no DECAL combo here

// Globals
static const bool g_bSkinning		= SKINNING ? true : false;
static const Dx9ConstArray cBaseTexCoordTransform = { SHADER_SPECIFIC_CONST_0 };

#ifdef SHADER_MODEL_VS_3_0
// NOTE: cMorphTargetTextureDim.xy = target dimensions,
//		 cMorphTargetTextureDim.z = 4tuples/morph
#define cMorphTargetTextureDim		c[SHADER_SPECIFIC_CONST_6].xyz
#define cMorphSubrect				c[SHADER_SPECIFIC_CONST_7]

DX9_SAMPLER( 0 ) Sampler2D morphSampler;
#endif

// Structs
struct VS_INPUT
{
	float4 vPos					: POSITION;		// Position
	float4 vNormal				: NORMAL;		// Normal
	float4 vBoneWeights			: BLENDWEIGHT;	// Skin weights
	float4 vBoneIndices			: BLENDINDICES;	// Skin indices
	float4 vTexCoord0			: TEXCOORD0;	// Base texture coordinates

	float4 vTangent				: TANGENT;

	// Position and normal/tangent deltas
	float3 vPosFlex				: POSITION1;
	float3 vNormalFlex			: NORMAL1;

	#ifdef SHADER_MODEL_VS_3_0
		float vVertexID				: POSITION2;
	#endif
};

struct VS_OUTPUT
{
	float4 vProjPosition		: SV_Position;		// Projection-space position
	float clip[8]				: SV_ClipDistance;
	float4 fog					: FOG;

	float4 vWorldNormal			: TEXCOORD0;	// World-space normal
	float4 vProjPosForRefract	: TEXCOORD1;
	float4 vWorldViewVector		: TEXCOORD2;

	float4 mTangentSpaceTranspose0	: TEXCOORD3;
	float4 mTangentSpaceTranspose1	: TEXCOORD4;
	float4 mTangentSpaceTranspose2	: TEXCOORD5;
	float4 vTexCoord0				: TEXCOORD6;
};

// Main
VS_OUTPUT main( const VS_INPUT i )
{
	// Valve leaves this uninitialized
	VS_OUTPUT o = ( VS_OUTPUT )0;
	o.fog = 1;

	// Flexes coming in from a separate stream (contribution masked by cFlexScale.x)
	float4 vObjPosition = i.vPos;
	float3 vObjNormal;

	float4 vObjTangent = 0;
	if ( BUMPMAP )
	{
		DecompressVertex_NormalTangent( i.vNormal, i.vTangent, vObjNormal, vObjTangent );

#ifdef SHADER_MODEL_VS_3_0
		if ( MORPHING )
		{
			ApplyMorph( morphSampler, cMorphTargetTextureDim, cMorphSubrect, i.vVertexID, float3( 0, 0, 0 ), vObjPosition.xyz, vObjNormal, vObjTangent.xyz );
		}
		else
#endif
		{
			ApplyMorph( i.vPosFlex, i.vNormalFlex, vObjPosition.xyz, vObjNormal, vObjTangent.xyz );
		}
	}
	else // !BUMPMAP
	{
		DecompressVertex_Normal( i.vNormal, vObjNormal );

#ifdef SHADER_MODEL_VS_3_0
		if ( MORPHING )
		{
			ApplyMorph( morphSampler, cMorphTargetTextureDim, cMorphSubrect, i.vVertexID, float3( 0, 0, 0 ),
				vObjPosition.xyz, vObjNormal );
		}
		else
#endif
		{
			ApplyMorph( i.vPosFlex, i.vNormalFlex, vObjPosition.xyz, vObjNormal );
		}
	}

	// Transform the position
	float3 vWorldPosition = { 0.0f, 0.0f, 0.0f };
	float3 vWorldNormal = { 0.0f, 0.0f, 0.0f };
	float3 vWorldTangent = { 0.0f, 0.0f, 0.0f };
	float3 vWorldBinormal = { 0.0f, 0.0f, 0.0f };
	if ( BUMPMAP )
	{
		SkinPositionNormalAndTangentSpace( g_bSkinning, vObjPosition, vObjNormal.xyz, vObjTangent.xyzw, i.vBoneWeights, i.vBoneIndices, vWorldPosition, vWorldNormal, vWorldTangent, vWorldBinormal );
	}
	else
	{
		SkinPositionAndNormal( g_bSkinning, vObjPosition, vObjNormal.xyz, i.vBoneWeights, i.vBoneIndices, vWorldPosition, vWorldNormal );
	}
	o.vWorldNormal.xyz = normalize( vWorldNormal.xyz );

	// Transform into projection space
	float4 vProjPosition = mul( float4( vWorldPosition, 1.0f ), cViewProj );
	o.vProjPosition = dx9_position( vProjPosition, o.clip );

	// Map projected position to the refraction texture
	float2 vRefractPos;
	vRefractPos.x = vProjPosition.x;
	vRefractPos.y = -vProjPosition.y; // Invert Y
	vRefractPos = (vRefractPos + vProjPosition.w) * 0.5f;
	o.vProjPosForRefract.xyz = float3(vRefractPos.x, vRefractPos.y, vProjPosition.w);

	// View vector
	float3 vWorldViewVector = normalize (vWorldPosition.xyz - cEyePos.xyz);
	o.vWorldViewVector.xyz = vWorldViewVector.xyz;

	// Tangent space transform
	if ( BUMPMAP )
	{
		o.mTangentSpaceTranspose0.xyz = float3( vWorldTangent.x, vWorldBinormal.x, vWorldNormal.x );
		o.mTangentSpaceTranspose1.xyz = float3( vWorldTangent.y, vWorldBinormal.y, vWorldNormal.y );
		o.mTangentSpaceTranspose2.xyz = float3( vWorldTangent.z, vWorldBinormal.z, vWorldNormal.z );
	}

	// Texture coordinates
	if ( BUMPMAP )
	{
		o.vTexCoord0.x = dot( i.vTexCoord0.xy, cBaseTexCoordTransform[0].xy );
		o.vTexCoord0.y = dot( i.vTexCoord0.xy, cBaseTexCoordTransform[1].xy );
	}

	return o;
}
