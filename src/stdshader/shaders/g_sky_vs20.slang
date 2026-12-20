// GMod's own (2D skybox paint), no source. Written from its compiled shader.

#include "common_vs_fxc.slang"

struct VS_INPUT
{
	float3 vPos						: POSITION;
};

struct VS_OUTPUT
{
	float4 projPos					: SV_Position;
	float clip[8]					: SV_ClipDistance;
	float4 fog						: FOG;

	float4 worldPos					: TEXCOORD0;
};

VS_OUTPUT main( const VS_INPUT v )
{
	VS_OUTPUT o = ( VS_OUTPUT )0;
	o.fog = 1;	// doesn't write fog, d3d9 then has none
	o.projPos = dx9_position( mul( float4( v.vPos, 1 ), cViewProj ), o.clip );
	o.worldPos.xyz = v.vPos;
	return o;
}
