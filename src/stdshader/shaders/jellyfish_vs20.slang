// GMod's own (JellyFish), no source. Written from its compiled shader.
// STATIC: "CUBEMAP"				"0..1"
// DYNAMIC: "DOWATERFOG"			"0..1"
// DYNAMIC: "SKINNING"				"0..1"
// DYNAMIC: "COMPRESSED_VERTS"		"0..1"
// TARGETS: vs20

#include "common_vs_fxc.slang"

static const bool g_bSkinning		= SKINNING ? true : false;
static const int  g_FogType			= DOWATERFOG;

#define cView						Dx9Matrix4x4( SHADER_SPECIFIC_CONST_0 )
#define cTime						c[SHADER_SPECIFIC_CONST_5].x

struct VS_INPUT
{
	float4 vPos						: POSITION;
	float4 vBoneWeights				: BLENDWEIGHT;
	float4 vBoneIndices				: BLENDINDICES;
	float4 vNormal					: NORMAL;
	float4 vTexCoord0				: TEXCOORD0;
};

struct VS_OUTPUT
{
	float4 projPos					: SV_Position;
	float clip[8]					: SV_ClipDistance;
	float4 fog						: FOG;

	float4 gradientTexCoord			: TEXCOORD0;		// rim + time, 0
	float4 baseTexCoord				: TEXCOORD1;
	float4 worldPos_ProjPosZ		: TEXCOORD2;
	float4 worldVertToEyeVector		: TEXCOORD3;		// CUBEMAP
	float4 worldSpaceNormal			: TEXCOORD4;		// CUBEMAP
	float4 fogFactorW				: COLOR1;
};

VS_OUTPUT main( const VS_INPUT v )
{
	VS_OUTPUT o = ( VS_OUTPUT )0;

	float3 vNormal;
	DecompressVertex_Normal( v.vNormal, vNormal );

	float3 worldNormal, worldPos;
	SkinPositionAndNormal(
		g_bSkinning,
		v.vPos, vNormal,
		v.vBoneWeights, v.vBoneIndices,
		worldPos, worldNormal );

	float4 vProjPos = mul( float4( worldPos, 1 ), cViewProj );
	o.projPos = dx9_position( vProjPos, o.clip );

	// facing ratio in view space
	float3 viewNormal = normalize( mul( worldNormal, Dx9Upper3x3( cView ) ) );
	float3 viewPos = mul( float4( worldPos, 1 ), cView ).xyz;
	o.gradientTexCoord.x = dot( normalize( -viewPos ), viewNormal ) + cTime;
	o.gradientTexCoord.y = 0;

	o.baseTexCoord.xy = v.vTexCoord0.xy;
	o.worldPos_ProjPosZ.xyz = worldPos;
	o.worldPos_ProjPosZ.w = dot( float4( worldPos, 1 ), cViewProjZ );

	if ( CUBEMAP )
	{
		o.worldVertToEyeVector.xyz = cEyePos - worldPos;
		o.worldSpaceNormal.xyz = worldNormal;
	}

	o.fogFactorW = CalcFog( worldPos, vProjPos.xyz, g_FogType );
	o.fog = o.fogFactorW.x;

	o.fogFactorW = dx9_color( o.fogFactorW );
	return o;
}
