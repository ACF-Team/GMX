//  DYNAMIC: "COMPRESSED_VERTS"		"0..1"
//	DYNAMIC: "SKINNING"				"0..1"
// TARGETS: vs20

#include "common_vs_fxc.slang"

static const bool g_bSkinning		= SKINNING ? true : false;

#define cDepthFactor			c[SHADER_SPECIFIC_CONST_0].xy

struct VS_INPUT
{
	float4 vPos				: POSITION;
	float4 vBoneWeights		: BLENDWEIGHT;
	float4 vBoneIndices		: BLENDINDICES;
};

struct VS_OUTPUT
{
	float4 projPos					: SV_Position;
	float clip[8]					: SV_ClipDistance;
	float4 fog						: FOG;
	float4 zValue					: TEXCOORD0;
};

VS_OUTPUT main( const VS_INPUT v )
{
	VS_OUTPUT o = ( VS_OUTPUT )0;
	o.fog = 1;	// Valve's doesn't write fog, d3d9 then has none

	float3 worldPos;
	SkinPosition( g_bSkinning, v.vPos, v.vBoneWeights, v.vBoneIndices, worldPos );
	float4 projPos = mul( float4( worldPos, 1 ), cViewProj );
	o.projPos = dx9_position( projPos, o.clip );
	o.zValue.x = (projPos.z - cDepthFactor.y) / cDepthFactor.x;
	o.zValue.y = (projPos.w - cDepthFactor.y) / cDepthFactor.x;
	return o;
}
