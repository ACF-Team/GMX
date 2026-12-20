// DYNAMIC: "DOWATERFOG"	"0..1"

// TARGETS: vs20

#include "common_vs_fxc.slang"

static const int g_FogType	= DOWATERFOG;

#define cShaderConst0	c[SHADER_SPECIFIC_CONST_0]
#define cShaderConst1	c[SHADER_SPECIFIC_CONST_1]

struct VS_INPUT
{
	float4 vPos			: POSITION;
	float4 vTexCoord0	: TEXCOORD0;
	float4 vTexCoord1	: TEXCOORD1;
	float2 vTexCoord2	: TEXCOORD2;

	float4 vColor		: COLOR0;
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
	
	float4 worldPos_projPosZ		: TEXCOORD4;		// Necessary for pixel fog

	float4 vColor : COLOR0;

	float4 fogFactorW	: COLOR1;
};


VS_OUTPUT main( const VS_INPUT v )
{
	VS_OUTPUT o = ( VS_OUTPUT )0;

	float3 worldPos;
	worldPos = mul( v.vPos, cModel[0] );
	float4 vProjPos = mul( float4( worldPos, 1 ), cViewProj );
	o.projPos = dx9_position( vProjPos, o.clip );
	vProjPos.z = dot( float4( worldPos, 1 ), cViewProjZ );

	o.worldPos_projPosZ = float4( worldPos.xyz, vProjPos.z );

	o.fogFactorW = CalcFog( worldPos, vProjPos.xyz, g_FogType );
	o.fog = o.fogFactorW.x;


	// Compute the texture coordinates given the offset between
	// each bumped lightmap
	float2 offset;
	offset.x = v.vTexCoord2.x;
	offset.y = 0.0f;
	
	o.vTexCoord0.x = dot( v.vTexCoord0, cShaderConst0 );
	o.vTexCoord0.y = dot( v.vTexCoord0, cShaderConst1 );
	
	o.vTexCoord1.xy = offset + v.vTexCoord1.xy;
	o.vTexCoord2.xy = (offset * 2.0) + v.vTexCoord1.xy;	
	o.vTexCoord3.xy = (offset * 3.0) + v.vTexCoord1.xy;
	
	o.vColor = v.vColor;

	o.vColor = dx9_color( o.vColor );
	o.fogFactorW = dx9_color( o.fogFactorW );
	return o;
}
