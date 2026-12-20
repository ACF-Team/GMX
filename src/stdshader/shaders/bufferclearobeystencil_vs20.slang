#include "common_vs_fxc.slang"
// STATIC: "USESCOLOR" "0..1"
// TARGETS: vs20

struct VS_INPUT
{
	float4 vPos		: POSITION;
	float4 vColor	: COLOR0;
};

struct VS_OUTPUT
{
	float4 vProjPos		: SV_Position;
	float clip[8]		: SV_ClipDistance;
	float4 fog			: FOG;
	float4 vColor		: COLOR0;
};


VS_OUTPUT main( const VS_INPUT v )
{
	VS_OUTPUT o = ( VS_OUTPUT )0;
	o.fog = 1;	// Valve's doesn't write fog, d3d9 then has none

	float4 vProjPos;
	vProjPos.xyz = v.vPos.xyz;
	vProjPos.w = 1.0f;
	o.vProjPos = dx9_position( vProjPos, o.clip );

	if ( USESCOLOR == 1 )
	{
		o.vColor = v.vColor;
	}
	else
	{
		o.vColor = 1;	// Valve's doesn't write it, d3d9's unwritten colours are white
	}

	o.vColor = dx9_color( o.vColor );
	return o;
}
