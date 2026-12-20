// GMod's own, no source. Written from its compiled shader.

#include "common_vs_fxc.slang"

struct VS_INPUT
{
	float3 vPos						: POSITION;
	float2 vTexCoord				: TEXCOORD0;
	float4 vColor					: COLOR0;
};

struct VS_OUTPUT
{
	float4 projPos					: SV_Position;
	float clip[8]					: SV_ClipDistance;
	float4 fog						: FOG;

	float4 texCoord					: TEXCOORD0;
	float4 color					: COLOR0;
};

VS_OUTPUT main( const VS_INPUT v )
{
	VS_OUTPUT o = ( VS_OUTPUT )0;
	o.fog = 1;	// doesn't write fog, d3d9 then has none
	o.projPos = dx9_position( mul( float4( v.vPos, 1 ), cModelViewProj ), o.clip );
	o.texCoord.xy = v.vTexCoord;
	o.color = dx9_color( v.vColor );
	return o;
}
