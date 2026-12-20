// TARGETS: vs20
#include "common_vs_fxc.slang"

struct VS_INPUT
{
	float3 vPos						: POSITION;
	float2 vBaseTexCoord			: TEXCOORD0;
	float2 vBloomTexCoord			: TEXCOORD1;
};

struct VS_OUTPUT
{
	float4 projPos					: SV_Position;
	float clip[8]					: SV_ClipDistance;
	float4 fog						: FOG;
	float4 baseTexCoord				: TEXCOORD0;
	float4 bloomTexCoord			: TEXCOORD1;
};

VS_OUTPUT main( const VS_INPUT v )
{
	VS_OUTPUT o = ( VS_OUTPUT )0;
	o.fog = 1;	// Valve's doesn't write fog, d3d9 then has none

	o.projPos = dx9_position( float4( v.vPos, 1.0f ), o.clip );		// Just pass these iterators through...
	o.baseTexCoord.xy = v.vBaseTexCoord;
	o.bloomTexCoord.xy = v.vBloomTexCoord;
	return o;
}
