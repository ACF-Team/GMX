// TARGETS: vs20

#include "common_vs_fxc.slang"

struct VS_INPUT
{
	float3 vPos						: POSITION;
	float2 vScreenCoord				: TEXCOORD0;
};

struct VS_OUTPUT
{
	float4 vProjPos					: SV_Position;
	float clip[8]					: SV_ClipDistance;
	float4 fog						: FOG;
	float4 vScreenUV				: TEXCOORD0;
};


VS_OUTPUT main( const VS_INPUT v )
{
	VS_OUTPUT o = ( VS_OUTPUT )0;
	o.fog = 1;	// Valve's doesn't write fog, d3d9 then has none

	o.vProjPos = dx9_position( float4( v.vPos, 1.0f ), o.clip );
	o.vScreenUV.xy = v.vScreenCoord;

	return o;
}
