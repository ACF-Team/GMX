// GMod's own (pp/bloom), no source. Written from its compiled shader.

#include "common_ps_fxc.slang"

#define LevelR		c[0].x
#define LevelG		c[1].x
#define LevelB		c[2].x
#define ColorMul	c[3].x

DX9_SAMPLER( 0 ) Sampler2D Bloom;

struct PS_INPUT
{
	float4 fragCoord				: SV_Position;
	float4 fog						: FOG;
	float4 texCoord					: TEXCOORD0;
};

float4 main( PS_INPUT i ) : SV_Target
{
	float4 tex = tex2D( Bloom, i.texCoord.xy );
	float g = tex.g * LevelG;
	float grey = ( tex.b * LevelB + ( tex.r * LevelR + g ) ) * 0.333333343 * ( 1 - ColorMul );
	float r = tex.r * LevelR;
	float b = tex.b * LevelB;
	float4 col = float4( r * ColorMul + grey, g * ColorMul + grey, b * ColorMul + grey, 1 );
	return dx9_output( col, i.fragCoord, i.fog );
}
