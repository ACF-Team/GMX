// TARGETS: vs30
#include "common_vs_fxc.slang"

struct VS_INPUT
{
	float4 vPos				: POSITION;
	float2 vTexCoord		: TEXCOORD0;
};

struct VS_OUTPUT
{
	float4 vProjPos			: SV_Position;
	float clip[8]			: SV_ClipDistance;
	float4 fog				: FOG;
	float4 vTexCoord		: TEXCOORD0;
};

VS_OUTPUT main( const VS_INPUT v )
{
	VS_OUTPUT o = ( VS_OUTPUT )0;

	o.vProjPos = dx9_position( mul( v.vPos, cModelViewProj ), o.clip );
	o.vTexCoord.xy = v.vTexCoord;

	return o;
}
