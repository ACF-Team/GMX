// GMod's own (pp/refract), no source. Written from its compiled shader.

#include "common_ps_fxc.slang"

#define RefractAmount c[0].x

DX9_SAMPLER( 0 ) Sampler2D NormBuf;
DX9_SAMPLER( 1 ) Sampler2D BackBuf;

struct PS_INPUT
{
	float4 fragCoord				: SV_Position;
	float4 fog						: FOG;
	float4 texCoord					: TEXCOORD0;
};

float4 main( PS_INPUT i ) : SV_Target
{
	float2 t0 = i.texCoord.xy;
	float2 n = tex2D( NormBuf, t0 ).xy * 2 + tex2D( NormBuf, t0 + 0.00100000005 ).xy;
	n = tex2D( NormBuf, t0 + -0.00100000005 ).xy + n;
	n = tex2D( NormBuf, t0 + float2( 0.00100000005, -0.00100000005 ) ).xy + n;
	n = tex2D( NormBuf, t0 + float2( -0.00100000005, 0.00100000005 ) ).xy + n;
	n = n * 0.166666672 + -0.501960814;
	float4 col = tex2D( BackBuf, n * ( RefractAmount * 0.25 ) + t0 );
	return dx9_output( col, i.fragCoord, i.fog );
}
