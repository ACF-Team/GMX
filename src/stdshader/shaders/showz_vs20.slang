// TARGETS: vs20

#include "common_vs_fxc.slang"

struct VS_INPUT
{
	// If this is float4, and the input is float3, the w component defaults to one.
	float4 vPos				: POSITION; 
	float4 vBaseTexCoords	: TEXCOORD0;
};

struct VS_OUTPUT
{
	float4 projPos			: SV_Position;
	float clip[8]			: SV_ClipDistance;
	float4 fog				: FOG;
	float4 vBaseTexCoords	: TEXCOORD0;
};

VS_OUTPUT main( const VS_INPUT v )
{
	VS_OUTPUT o = ( VS_OUTPUT )0;
	o.fog = 1;

	float4 projPos;

	projPos = mul( v.vPos, cModelViewProj );
	o.projPos = dx9_position( projPos, o.clip );

	o.vBaseTexCoords.xy = v.vBaseTexCoords.xy;	
	return o;
}
