// GMod's own (pp/sobel), no source. Written from its compiled shader.
// TARGETS: ps20 ps20b

#include "common_ps_fxc.slang"

#define Threshold c[2].x

DX9_SAMPLER( 0 ) Sampler2D ScreenSampler;

struct PS_INPUT
{
	float4 fragCoord				: SV_Position;
	float4 fog						: FOG;
	float4 texCoord					: TEXCOORD0;
};

float4 main( PS_INPUT i ) : SV_Target
{
	float2 t0 = i.texCoord.xy;
	float3 w = float3( 0.300000012, 0.589999974, 0.109999999 );
	float L4 = dot( tex2D( ScreenSampler, t0 + float2( 0, 0.00156250002 ) ).xyz, w );
	float L8 = dot( tex2D( ScreenSampler, t0 + float2( 0, -0.00156250002 ) ).xyz, w );
	float L7 = dot( tex2D( ScreenSampler, t0 + float2( -0.00156250002, -0.00156250002 ) ).xyz, w );
	float L6 = dot( tex2D( ScreenSampler, t0 + float2( 0.00156250002, -0.00156250002 ) ).xyz, w );
	float L5 = dot( tex2D( ScreenSampler, t0 + float2( -0.00156250002, 0.00156250002 ) ).xyz, w );
	float L3 = dot( tex2D( ScreenSampler, t0 + float2( 0.00156250002, 0.00156250002 ) ).xyz, w );
	float L2 = dot( tex2D( ScreenSampler, t0 + float2( 0.00156250002, 0.00139999995 ) ).xyz, w );	// 0.0014, GMod's typo
	float L1 = dot( tex2D( ScreenSampler, t0 + float2( -0.00156250002, 0 ) ).xyz, w );
	float4 col = tex2D( ScreenSampler, t0 );

	float gy = -2 * L4 + ( ( ( 2 * L8 + L7 ) + L6 ) - L5 );
	gy = gy - L3;
	float gx = -2 * L1 + ( -L5 + ( 2 * L2 + ( L6 + L3 ) ) );
	gx = -L7 + gx;
	float e = gx * gx + gy * gy - Threshold;
	col *= e >= 0 ? 0 : 1;
	return dx9_output( col, i.fragCoord, i.fog );
}
