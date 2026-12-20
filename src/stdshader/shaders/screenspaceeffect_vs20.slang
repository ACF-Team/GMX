// From the Alien Swarm SDK, GMod's matches it
// STATIC: "VERTEXCOLOR" "0..1" [=0]
// STATIC: "TRANSFORMVERTS" "0..1" [=0]

#include "common_vs_fxc.slang"

struct VS_INPUT
{
	float3 vPos						: POSITION;
	float2 vBaseTexCoord			: TEXCOORD0;
	float4 vColor					: COLOR0;
};

struct VS_OUTPUT
{
	float4 projPos					: SV_Position;
	float clip[8]					: SV_ClipDistance;
	float4 fog						: FOG;

	float4 baseTexCoord				: TEXCOORD0;
	float4 vColor					: TEXCOORD1;
};

VS_OUTPUT main( const VS_INPUT v )
{
	VS_OUTPUT o = ( VS_OUTPUT )0;
	o.fog = 1;	// Valve's doesn't write fog, d3d9 then has none

	float4 projPos;
	if ( TRANSFORMVERTS )
		projPos = mul( float4( v.vPos.xyz, 1.0f ), cModelViewProj );
	else
		projPos = float4( v.vPos, 1.0f );
	o.projPos = dx9_position( projPos, o.clip );

	o.baseTexCoord.xy = v.vBaseTexCoord;

	if ( VERTEXCOLOR )
		o.vColor.rgba = v.vColor.rgba;

	return o;
}
