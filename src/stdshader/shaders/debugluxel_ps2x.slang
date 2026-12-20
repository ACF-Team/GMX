// GMod's version multiplies by the vertex colour, from its compiled shader
// TARGETS: ps20 ps20b

#include "common_ps_fxc.slang"

DX9_SAMPLER( 0 ) Sampler2D TextureSampler;

struct PS_INPUT
{
	float4 fragCoord		: SV_Position;
	float4 fog				: FOG;
	float4 baseTexCoord		: TEXCOORD0;
	float4 color			: COLOR0;
};

float4 main( PS_INPUT i ) : SV_Target
{
	return dx9_output( tex2D( TextureSampler, i.baseTexCoord.xy ) * i.color, i.fragCoord, i.fog );
}
