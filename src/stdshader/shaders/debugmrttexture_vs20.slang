// TARGETS: vs20
#include "common_vs_fxc.slang"

struct VS_INPUT
{
	float3 vPos							: POSITION;
	float2 vBaseTexCoord				: TEXCOORD0;
};

struct VS_OUTPUT
{
	float4 projPos					: SV_Position;
	float clip[8]					: SV_ClipDistance;
	float4 fog						: FOG;
	float4 baseTexCoord				: TEXCOORD0;
};

VS_OUTPUT main( const VS_INPUT v )
{
	VS_OUTPUT o = ( VS_OUTPUT )0;
	o.fog = 1;	// Valve's doesn't write fog, d3d9 then has none

	float4 projPos;
	float3 worldPos;

	projPos = mul( float4( v.vPos, 1 ), cModelViewProj );
	o.projPos = dx9_position( projPos, o.clip );

	o.baseTexCoord.xy = v.vBaseTexCoord;
	return o;
}
