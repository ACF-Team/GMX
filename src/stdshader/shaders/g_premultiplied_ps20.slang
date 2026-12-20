// GMod's own, no source. Written from its compiled shader.

#include "common_ps_fxc.slang"

DX9_SAMPLER( 0 ) Sampler2D RT;

struct PS_INPUT
{
	float4 fragCoord				: SV_Position;
	float4 fog						: FOG;
	float4 texCoord					: TEXCOORD0;
};

float4 main( PS_INPUT i ) : SV_Target
{
	return dx9_output( tex2D( RT, i.texCoord.xy ), i.fragCoord, i.fog );
}
