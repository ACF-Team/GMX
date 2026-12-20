// GMod's own (pp/sharpen), no source. Written from its compiled shader.

#include "common_ps_fxc.slang"

#define Contrast	c[0].x
#define Distance	c[1].x

DX9_SAMPLER( 0 ) Sampler2D FullScreen;

struct PS_INPUT
{
	float4 fragCoord				: SV_Position;
	float4 fog						: FOG;
	float4 texCoord					: TEXCOORD0;
};

float4 main( PS_INPUT i ) : SV_Target
{
	float4 ahead = tex2D( FullScreen, i.texCoord.xy + Distance );
	float4 here = tex2D( FullScreen, i.texCoord.xy );
	float4 behind = tex2D( FullScreen, i.texCoord.xy - Distance );
	float4 col = behind * -Contrast + ( ahead * Contrast + here );
	return dx9_output( col, i.fragCoord, i.fog );
}
