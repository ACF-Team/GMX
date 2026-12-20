// GMod's own (pp/sunbeams), no source. Written from its compiled shader.

#include "common_ps_fxc.slang"

#define Darken		c[0].x
#define Multiply	c[1].x
#define SunSize_C	c[2].x
#define SunX		c[3].x
#define SunY		c[4].x

DX9_SAMPLER( 0 ) Sampler2D FullScreen;

struct PS_INPUT
{
	float4 fragCoord				: SV_Position;
	float4 fog						: FOG;
	float4 texCoord					: TEXCOORD0;
};

float4 main( PS_INPUT i ) : SV_Target
{
	float2 t0 = i.texCoord.xy;
	float4 col = tex2D( FullScreen, t0 );
	float2 sun = float2( SunX, SunY );
	float2 d = t0 - sun;
	float rl = rsqrt( dot( d, d ) );
	float len = 1.0 / rl;
	float2 step = d * rl * min( SunSize_C, len );
	float fade = 1 - len;
	static const float k[8] = { 0, 0.125, 0.25, 0.375, 0.5, 0.625, 0.75, 0.875 };
	for ( int n = 0; n < 8; n++ )
	{
		float4 s = tex2D( FullScreen, n == 0 ? sun + 0 : step * k[n] + sun );
		col = min( max( s - Darken, 0 ), 10 ) * fade * Multiply + col;
	}
	return dx9_output( col, i.fragCoord, i.fog );
}
