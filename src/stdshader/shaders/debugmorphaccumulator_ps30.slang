// TARGETS: ps30
#define HDRTYPE HDR_TYPE_NONE
#include "common_ps_fxc.slang"

struct PS_INPUT
{
	float4 fragCoord		: SV_Position;
	float4 fog				: FOG;
	float4 vTexCoord		: TEXCOORD0;
};

DX9_SAMPLER( 0 ) Sampler2D MorphAccumulator;

float4 main( PS_INPUT i ) : SV_Target
{
	float4 vDeltas = tex2D( MorphAccumulator, i.vTexCoord.xy );
	return dx9_output( float4( abs( vDeltas.x ), abs( vDeltas.z ), abs( vDeltas.y ) + abs( vDeltas.w ), 1.0f ), i.fragCoord, i.fog );
}
