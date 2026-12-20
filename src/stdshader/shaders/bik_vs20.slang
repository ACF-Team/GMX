//	DYNAMIC: "DOWATERFOG"			"0..1"

// TARGETS: vs20

#include "common_vs_fxc.slang"
 
static const int  g_FogType			= DOWATERFOG;

struct VS_INPUT
{
	float4 vPos				: POSITION;
	float4 vTexCoord0		: TEXCOORD0;
};

struct VS_OUTPUT
{
	float4 projPos					: SV_Position;		// Projection-space position	
	float clip[8]					: SV_ClipDistance;
	float4 fog						: FOG;
	float4 baseTexCoord				: TEXCOORD0;		// Base texture coordinate
	float4 worldPos_projPosZ		: TEXCOORD1;		// Necessary for water fog dest alpha
	float4 fogFactorW				: COLOR1;
};

VS_OUTPUT main( const VS_INPUT v )
{
	VS_OUTPUT o = ( VS_OUTPUT )0;

	float4 projPos;
	float3 worldPos;

	projPos = mul( float4( v.vPos.xyz, 1 ), cModelViewProj );
	o.projPos = dx9_position( projPos, o.clip );

	worldPos = mul( float4( v.vPos.xyz, 1 ), cModel[0] );

	o.fogFactorW.w = CalcFog( worldPos, projPos.xyz, g_FogType );
	o.fog = o.fogFactorW.w;

	o.worldPos_projPosZ = float4( worldPos, projPos.z );
	o.baseTexCoord.xy = v.vTexCoord0.xy;

	o.fogFactorW = dx9_color( o.fogFactorW );
	return o;
}
