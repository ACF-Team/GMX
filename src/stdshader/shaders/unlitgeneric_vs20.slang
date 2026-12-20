// STATIC: "VERTEXCOLOR"			"0..1"
// DYNAMIC: "COMPRESSED_VERTS"		"0..1"
// DYNAMIC: "DOWATERFOG"			"0..1"
// DYNAMIC: "SKINNING"				"0..1"

// TARGETS: vs20

#include "common_vs_fxc.slang"

static const int g_FogType			= DOWATERFOG;
static const bool g_bSkinning		= SKINNING ? true : false;

static const Dx9ConstArray cBaseTextureTransform	= { SHADER_SPECIFIC_CONST_0 };
static const Dx9ConstArray cMaskTextureTransform	= { SHADER_SPECIFIC_CONST_2 };
static const Dx9ConstArray cDetailTextureTransform	= { SHADER_SPECIFIC_CONST_4 };
#define g_vVertexColor				c[SHADER_SPECIFIC_CONST_6]

struct VS_INPUT
{
	float4 vPos			: POSITION;
	float4 vBoneWeights	: BLENDWEIGHT;
	float4 vBoneIndices	: BLENDINDICES;
	float4 vNormal		: NORMAL;
	float4 vColor		: COLOR0;
	float4 vTexCoord0	: TEXCOORD0;
};

struct VS_OUTPUT
{
	float4 projPos		: SV_Position;
	float clip[8]		: SV_ClipDistance;
	float4 fog			: FOG;
	float4 vTexCoord0	: TEXCOORD0;
	float4 vTexCoord1	: TEXCOORD1;
	float4 vTexCoord2	: TEXCOORD2;
	float4 vTexCoord3	: TEXCOORD3;

	float4 vColor		: COLOR0;
	float4 fogFactorW	: COLOR1;

	float4 worldPos_projPosZ : TEXCOORD7;		// Necessary for pixel fog
};

// mul( v, (float2x4)m ), the vector truncates to two and the rows are the two registers
float4 MulFloat2x4( float4 v, Dx9ConstArray m )
{
	return v.x * m[0] + v.y * m[1];
}

VS_OUTPUT main( const VS_INPUT v )
{
	VS_OUTPUT o = ( VS_OUTPUT )0;

	float3 worldPos;
	float3 worldNormal;

	//------------------------------------------------------------------------------
	// Vertex blending
	//------------------------------------------------------------------------------
	SkinPosition( g_bSkinning, v.vPos, v.vBoneWeights, v.vBoneIndices, worldPos );

	float4 vProjPos = mul( float4( worldPos, 1 ), cViewProj );
	o.projPos = dx9_position( vProjPos, o.clip );
	vProjPos = dot( float4( worldPos, 1 ), cViewProjZ );
	o.worldPos_projPosZ = float4( worldPos.xyz, vProjPos.z );

	//------------------------------------------------------------------------------
	// Fog
	//------------------------------------------------------------------------------
	o.fogFactorW = CalcFog( worldPos, vProjPos.xyz, g_FogType );
	o.fog = o.fogFactorW.x;

	//------------------------------------------------------------------------------
	// Texture coord transforms
	//------------------------------------------------------------------------------
	o.vTexCoord0.xy = MulFloat2x4( v.vTexCoord0, cBaseTextureTransform ).xy;
	o.vTexCoord3.xy = MulFloat2x4( v.vTexCoord0, cDetailTextureTransform ).xy;

	o.vColor = cModulationColor;
	
	if ( VERTEXCOLOR )
	{
		// 0 or 1 for g_vVertexColor.x, eliminating a bool
		o.vColor = lerp( o.vColor, o.vColor * v.vColor, g_vVertexColor.x );
	}

	o.vColor = dx9_color( o.vColor );
	o.fogFactorW = dx9_color( o.fogFactorW );
	return o;
}
