// DYNAMIC: "COMPRESSED_VERTS"	"0..1"
// DYNAMIC: "DOWATERFOG"		"0..1"
// DYNAMIC: "SKINNING"			"0..1"
// TARGETS: vs20

#include "common_vs_fxc.slang"

static const int g_FogType	= DOWATERFOG;
static const bool g_bSkinning		= SKINNING ? true : false;


struct VS_INPUT
{
	float4 vPos				: POSITION;
	float4 vBoneWeights		: BLENDWEIGHT;
	float4 vBoneIndices		: BLENDINDICES;
	float4 vNormal			: NORMAL;
};

struct VS_OUTPUT
{
	float4 vProjPos		: SV_Position;
	float clip[8]		: SV_ClipDistance;

	float4 vDiffuse		: COLOR0;

	float4 fogFactorW	: COLOR1;

	float4 fog			: FOG;
};


VS_OUTPUT main( const VS_INPUT v )
{
	VS_OUTPUT o = ( VS_OUTPUT )0;

	float3 vObjNormal;
	DecompressVertex_Normal( v.vNormal, vObjNormal );

	float3 worldPos, worldNormal;
	SkinPositionAndNormal( g_bSkinning, v.vPos, vObjNormal, v.vBoneWeights, v.vBoneIndices, worldPos, worldNormal );

	float4 vProjPos = mul( float4( worldPos, 1 ), cViewProj );
	o.vProjPos = dx9_position( vProjPos, o.clip );

	o.fogFactorW = CalcFog( worldPos, vProjPos.xyz, g_FogType );
	o.fog = o.fogFactorW;

	// stick the normal in the color channel
	o.vDiffuse.rgb = worldNormal;
	o.vDiffuse.a = 1.0f;

	o.vDiffuse = dx9_color( o.vDiffuse );
	o.fogFactorW = dx9_color( o.fogFactorW );
	return o;
}
