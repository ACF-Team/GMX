// DYNAMIC: "DOWATERFOG"	"0..1"
// DYNAMIC: "SKINNING"		"0..1"

// TARGETS: vs20

#include "common_vs_fxc.slang"

static const int g_FogType	= DOWATERFOG;
static const bool g_bSkinning = SKINNING ? true : false;

struct VS_INPUT
{
	float4 vPos				: POSITION;
	float4 vBoneWeights		: BLENDWEIGHT;
	float4 vBoneIndices		: BLENDINDICES;
};

struct VS_OUTPUT
{
	float4 vProjPos		: SV_Position;
	float clip[8]		: SV_ClipDistance;
	float4 fog			: FOG;
};


VS_OUTPUT main( const VS_INPUT v )
{
	VS_OUTPUT o = ( VS_OUTPUT )0;
	o.fog = 1;

	float3 worldPos;
	SkinPosition( g_bSkinning, v.vPos, v.vBoneWeights, v.vBoneIndices, worldPos );
	
	o.vProjPos = dx9_position( mul( float4( worldPos, 1 ), cViewProj ), o.clip );
	
	return o;
}
