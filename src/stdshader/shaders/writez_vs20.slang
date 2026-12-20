// DYNAMIC: "COMPRESSED_VERTS"			"0..1"
// DYNAMIC: "DOWATERFOG"				"0..1"

// TARGETS: vs20

#include "common_vs_fxc.slang"

struct VS_INPUT
{
	float4 vPos		: POSITION;
};

struct VS_OUTPUT
{
	float4 projPos		: SV_Position;
	float clip[8]		: SV_ClipDistance;
	float4 fog			: FOG;
};


VS_OUTPUT main( const VS_INPUT v )
{
	VS_OUTPUT o = ( VS_OUTPUT )0;
	o.fog = 1;

	o.projPos = dx9_position( mul( v.vPos, cModelViewProj ), o.clip );

	return o;
}
