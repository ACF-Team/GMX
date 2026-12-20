// GMod's own (pp/bloom's downsample), no source. Written from its compiled shader.

#include "common_ps_fxc.slang"

#define g_darken	c[0].x
#define g_multiply	c[1].x
#define g_sizex		c[2].x
#define g_sizey		c[3].x

DX9_SAMPLER( 0 ) Sampler2D BaseTextureSampler;

struct PS_INPUT
{
	float4 fragCoord				: SV_Position;
	float4 fog						: FOG;
	float4 texCoord					: TEXCOORD0;
};

float4 main( PS_INPUT i ) : SV_Target
{
	float2 t0 = i.texCoord.xy;
	float3 sum = tex2D( BaseTextureSampler, t0 ).xyz * 2 + tex2D( BaseTextureSampler, float2( g_sizex, -g_sizey ) + t0 ).xyz;
	sum = tex2D( BaseTextureSampler, float2( g_sizex, g_sizey ) + t0 ).xyz + sum;
	sum = tex2D( BaseTextureSampler, float2( -g_sizex, -g_sizey ) + t0 ).xyz + sum;
	sum = tex2D( BaseTextureSampler, float2( -g_sizex, g_sizey ) + t0 ).xyz + sum;
	sum = tex2D( BaseTextureSampler, float2( -0.0, -g_sizey ) + t0 ).xyz + sum;
	sum = tex2D( BaseTextureSampler, float2( -0.0, g_sizey ) + t0 ).xyz + sum;
	sum = tex2D( BaseTextureSampler, float2( g_sizex, -0.0 ) + t0 ).xyz + sum;
	sum = tex2D( BaseTextureSampler, float2( -g_sizex, -0.0 ) + t0 ).xyz + sum;
	float4 col = float4( max( sum * 0.100000001 - g_darken, 0 ) * g_multiply, 1 );
	return dx9_output( col, i.fragCoord, i.fog );
}
