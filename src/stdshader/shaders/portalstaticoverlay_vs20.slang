// STATIC: "MODEL"			"0..1"

// DYNAMIC: "SKINNING"		"0..1"

// TARGETS: vs20

#include "common_vs_fxc.slang"

static const bool g_bSkinning	= SKINNING ? true : false;
static const bool g_bModel		= MODEL ? true : false;

struct VS_INPUT
{
	float4 vPos							: POSITION;

	float4 vBoneWeights					: BLENDWEIGHT;
	float4 vBoneIndices					: BLENDINDICES;
	float4 vTexCoord					: TEXCOORD0;
};


struct VS_OUTPUT
{
	float4 vProjPos					: SV_Position;
	float clip[8]					: SV_ClipDistance;
	float4 vTexCoord1				: TEXCOORD0;
	float4 vTexCoord2				: TEXCOORD1; //just a copy of vTexCoord1, ps11 compatibility issue
	float4 vFog						: FOG;
	
	float4 worldPos_projPosZ		: TEXCOORD7;		// Necessary for pixel fog
};


VS_OUTPUT main( const VS_INPUT v )
{
	VS_OUTPUT o = ( VS_OUTPUT )0;

	float3 worldPos;
	if( MODEL == 1 )
	{
		SkinPosition( 
				g_bSkinning, 
				v.vPos,
				v.vBoneWeights, v.vBoneIndices,
				worldPos );
	}
	else
	{
		// float3 * float4x3, fxc drops the translation row
		worldPos = mul( v.vPos.xyz, Dx9Upper3x3( cModel[0] ) );
	}
	
	float4 vProjPos = mul( float4( worldPos, 1 ), cViewProj );
	o.vProjPos = dx9_position( vProjPos, o.clip );
	o.worldPos_projPosZ = float4( worldPos.xyz, vProjPos.z );
	o.vTexCoord1.xy = v.vTexCoord.xy;
	o.vTexCoord2.xy = v.vTexCoord.xy;
	o.vFog = CalcFog( worldPos, vProjPos.xyz, FOGTYPE_RANGE );

	return o;
}
