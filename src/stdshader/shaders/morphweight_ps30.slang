// TARGETS: ps30
#define HDRTYPE HDR_TYPE_NONE
#include "common_ps_fxc.slang"

struct PS_INPUT
{
	float4 fragCoord			: SV_Position;
	float4 fog					: FOG;
	float4 vMorphWeights		: TEXCOORD0;
};

float4 main( PS_INPUT i ) : SV_Target
{
	return dx9_output( i.vMorphWeights, i.fragCoord, i.fog );
}
