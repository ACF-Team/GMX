//	STATIC: "ONLY_PROJECT_POSITION"	"0..1" [XBOX]
//	STATIC: "ONLY_PROJECT_POSITION"	"0..0" [PC]
//  STATIC: "COLOR_DEPTH"			"0..1"
//  STATIC: "TREESWAY"				"0..2"

//	DYNAMIC: "COMPRESSED_VERTS"		"0..1"
//	DYNAMIC: "SKINNING"				"0..1"
//  DYNAMIC: "MORPHING"				"0..1"  [vs30]

// TARGETS: vs20 vs30

#include "common_vs_fxc.slang"

// no DECAL combo here

static const bool g_bSkinning = SKINNING ? true : false;

#define cBaseTextureTransform		c[SHADER_SPECIFIC_CONST_0]
#define cBaseTextureTransform1		c[SHADER_SPECIFIC_CONST_0 + 1]

#ifdef SHADER_MODEL_VS_3_0
// NOTE: cMorphTargetTextureDim.xy = target dimensions,
//		 cMorphTargetTextureDim.z = 4tuples/morph
#define cMorphTargetTextureDim		c[SHADER_SPECIFIC_CONST_6].xyz
#define cMorphSubrect				c[SHADER_SPECIFIC_CONST_7]

DX9_SAMPLER( 0 ) Sampler2D morphSampler;
#endif

#define g_vTreeSwayParams0			c[SHADER_SPECIFIC_CONST_2]
#define g_vTreeSwayParams1			c[SHADER_SPECIFIC_CONST_3]
#define g_vTreeSwayParams2			c[SHADER_SPECIFIC_CONST_4]
#define g_vTreeSwayParams3			c[SHADER_SPECIFIC_CONST_5]
#define g_vTreeSwayParams4			c[SHADER_SPECIFIC_CONST_9]

#define g_flTime				g_vTreeSwayParams0.x
#define g_vWindDir				g_vTreeSwayParams0.yz

#define g_flScrumbleFalloffCurve g_vTreeSwayParams1.x
#define g_flSwayFalloffCurve	g_vTreeSwayParams1.y
#define g_flScrumbleSpeed		g_vTreeSwayParams1.z
#define g_flFastSwaySpeedScale	g_vTreeSwayParams1.w


#define g_flHeight				g_vTreeSwayParams2.x
#define g_flStartHeight			g_vTreeSwayParams2.y
#define g_flRadius				g_vTreeSwayParams2.z
#define g_flStartRadius			g_vTreeSwayParams2.w

#define g_flSwaySpeed			g_vTreeSwayParams3.x
#define g_flSwayIntensity		g_vTreeSwayParams3.y
#define g_flScrumbleWaveCount	g_vTreeSwayParams3.z
#define g_flScrumbleIntensity	g_vTreeSwayParams3.w

#define g_flWindSpeedLerpStart	g_vTreeSwayParams4.x
#define g_flWindSpeedLerpEnd	g_vTreeSwayParams4.y

struct VS_INPUT
{
	float4 vPos					: POSITION;
	float2 vTexCoord			: TEXCOORD0;
	float4 vBoneWeights			: BLENDWEIGHT;
	float4 vBoneIndices			: BLENDINDICES;

	// Position delta stream
	float3 vPosFlex				: POSITION1;

#ifdef SHADER_MODEL_VS_3_0
	float vVertexID				: POSITION2;
#endif
};

struct VS_OUTPUT
{
	float4 vProjPos				: SV_Position;
	float clip[8]				: SV_ClipDistance;
	float4 fog					: FOG;

	float4 texCoord				: TEXCOORD0;
	float4 vWorldPos_projPosZ	: TEXCOORD1;
};

#include "tree_sway.slang"

VS_OUTPUT main( const VS_INPUT v )
{
	VS_OUTPUT o = ( VS_OUTPUT )0;
	o.fog = 1;
	float3 vWorldPos;
	float4 vPosition = v.vPos;

#ifdef SHADER_MODEL_VS_3_0
	if ( MORPHING )
	{
		ApplyMorph( morphSampler, cMorphTargetTextureDim, cMorphSubrect,
			v.vVertexID, float3(0, 0, 0), vPosition.xyz );
	}
	else
#endif
	{
		ApplyMorph( v.vPosFlex, vPosition.xyz );
	}

	if ( TREESWAY )
	{
		vPosition.xyz = ComputeTreeSway( vPosition.xyz, g_flTime );
	}

	SkinPosition( g_bSkinning, vPosition, v.vBoneWeights, v.vBoneIndices, vWorldPos );

	float4 vProjPos = mul( float4( vWorldPos, 1.0f ), cViewProj );

	o.vProjPos    = dx9_position( vProjPos, o.clip );

#if (ONLY_PROJECT_POSITION == 0)
	// GMod's transforms it
	o.texCoord.x = dot( v.vTexCoord.xy, cBaseTextureTransform.xy ) + cBaseTextureTransform.w;
	o.texCoord.y = dot( v.vTexCoord.xy, cBaseTextureTransform1.xy ) + cBaseTextureTransform1.w;
#endif

	if ( COLOR_DEPTH && !ONLY_PROJECT_POSITION )
	{
		o.vWorldPos_projPosZ.z = vProjPos.z;
		o.vWorldPos_projPosZ.w = vProjPos.w;
	}

	return o;
}
