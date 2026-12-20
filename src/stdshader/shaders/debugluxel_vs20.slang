// GMod's own version, written from its compiled shader. The combo's name is a guess.
// STATIC: "VERTEXCOLOR"	"0..1"

#include "common_vs_fxc.slang"

static const Dx9ConstArray cLightmapTexCoordTransform = { SHADER_SPECIFIC_CONST_0 };

struct VS_INPUT
{
	float3 vPos							: POSITION;
	float2 vLightmapTexCoord			: TEXCOORD1;
	float4 vColor						: COLOR0;
};

struct VS_OUTPUT
{
	float4 projPos					: SV_Position;
	float clip[8]					: SV_ClipDistance;
	float4 fog						: FOG;

	float4 baseTexCoord				: TEXCOORD0;
	float4 color					: COLOR0;
};

VS_OUTPUT main( const VS_INPUT v )
{
	VS_OUTPUT o = ( VS_OUTPUT )0;
	o.fog = 1;	// doesn't write fog, d3d9 then has none

	float3 worldPos = mul4x3( float4( v.vPos, 1 ), cModel[0] );
	o.projPos = dx9_position( mul( float4( worldPos, 1 ), cViewProj ), o.clip );

	o.baseTexCoord.x = dot( v.vLightmapTexCoord, cLightmapTexCoordTransform[0].xy ) + cLightmapTexCoordTransform[0].w;
	o.baseTexCoord.y = dot( v.vLightmapTexCoord, cLightmapTexCoordTransform[1].xy ) + cLightmapTexCoordTransform[1].w;

	o.color = dx9_color( VERTEXCOLOR ? v.vColor : float4( 1, 1, 1, 1 ) );
	return o;
}
