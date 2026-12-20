// GMod's own (pp/morph's refraction offsets), no source. Written from its compiled shader.

#include "common_ps_fxc.slang"

#define xAmt		c[0].x
#define yAmt		c[1].x
#define pressure	c[2].x

DX9_SAMPLER( 0 ) Sampler2D Textr;

struct PS_INPUT
{
	float4 fragCoord				: SV_Position;
	float4 fog						: FOG;
	float4 texCoord					: TEXCOORD0;
};

float4 main( PS_INPUT i ) : SV_Target
{
	float4 col = tex2D( Textr, i.texCoord.xy );
	col.x = col.w * ( pressure * xAmt );
	col.y = col.w * ( pressure * yAmt );
	return dx9_output( col, i.fragCoord, i.fog );
}
