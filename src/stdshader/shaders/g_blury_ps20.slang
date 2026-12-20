// GMod's own (pp/blury), no source. Written from its compiled shader.

#include "common_ps_fxc.slang"

#define BlurSizeV c[0].x
#define BlurSize BlurSizeV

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
	// GMod's order, from -5
	float4 col = tex2D( BaseTextureSampler, float2( 0, BlurSize * -5 ) + t0 ) * 0.00876399968;
	col = tex2D( BaseTextureSampler, float2( 0, BlurSize * -6 ) + t0 ) * 0.00221600011 + col;
	col = tex2D( BaseTextureSampler, float2( 0, BlurSize * -4 ) + t0 ) * 0.0269949995 + col;
	col = tex2D( BaseTextureSampler, float2( 0, BlurSize * -3 ) + t0 ) * 0.0647590011 + col;
	col = tex2D( BaseTextureSampler, float2( 0, BlurSize * -2 ) + t0 ) * 0.120985001 + col;
	col = tex2D( BaseTextureSampler, float2( 0, -BlurSize ) + t0 ) * 0.176033005 + col;
	col = tex2D( BaseTextureSampler, t0 ) * 0.199470997 + col;
	col = tex2D( BaseTextureSampler, float2( 0, BlurSize ) + t0 ) * 0.176033005 + col;
	col = tex2D( BaseTextureSampler, float2( 0, BlurSize * 2 ) + t0 ) * 0.120985001 + col;
	col = tex2D( BaseTextureSampler, float2( 0, BlurSize * 3 ) + t0 ) * 0.0647590011 + col;
	col = tex2D( BaseTextureSampler, float2( 0, BlurSize * 4 ) + t0 ) * 0.0269949995 + col;
	col = tex2D( BaseTextureSampler, float2( 0, BlurSize * 5 ) + t0 ) * 0.00876399968 + col;
	col = tex2D( BaseTextureSampler, float2( 0, BlurSize * 6 ) + t0 ) * 0.00221600011 + col;
	return dx9_output( col, i.fragCoord, i.fog );
}
