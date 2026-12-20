//	DYNAMIC: "DOWATERFOG"				"0..1"

// TARGETS: vs20

#include "common_vs_fxc.slang"

static const int g_FogType = DOWATERFOG;

struct VS_INPUT
{
	float3 vPos				: POSITION;
};

struct VS_OUTPUT
{
	float4 projPos			: SV_Position;
	float clip[8]			: SV_ClipDistance;
	float4 fog				: FOG;
	float4 eyeToVertVector	: TEXCOORD0;
	float4 vertexColor		: COLOR;
	
	float4 worldPos_projPosZ		: TEXCOORD7;		// Necessary for pixel fog
};

VS_OUTPUT main( const VS_INPUT v )
{
	VS_OUTPUT o = ( VS_OUTPUT )0;

	float4 vProjPos = mul( float4( v.vPos, 1 ), cModelViewProj );
	o.projPos = dx9_position( vProjPos, o.clip );

	float3 worldPos = mul( float4( v.vPos, 1 ), cModel[0] );
	o.worldPos_projPosZ = float4( worldPos.xyz, vProjPos.z );
	o.eyeToVertVector.xyz = worldPos - cEyePos;
	o.fog = CalcFog( worldPos, vProjPos.xyz, g_FogType );
	o.vertexColor = cModulationColor;

	o.vertexColor = dx9_color( o.vertexColor );
	return o;
}
