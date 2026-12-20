//  DYNAMIC: "COMPRESSED_VERTS"			"0..1"
// TARGETS: vs20

#include "common_vs_fxc.slang"

struct VS_INPUT
{
	float4 vPos			: POSITION;
	float4 vTexCoord0	: TEXCOORD0;
};

struct VS_OUTPUT
{
	float4 vProjPos		: SV_Position;
	float clip[8]		: SV_ClipDistance;
	float4 fog			: FOG;
	float4 vUv0			: TEXCOORD0;
};

VS_OUTPUT main( const VS_INPUT i )
{
	VS_OUTPUT o = ( VS_OUTPUT )0;
	o.fog = 1;	// Valve's doesn't write fog, d3d9 then has none
	o.vProjPos.xyzw = dx9_position( mul( i.vPos.xyzw, cModelViewProj ), o.clip );
	o.vUv0.xy = i.vTexCoord0.xy;
 	return o;
}
