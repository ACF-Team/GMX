// GMod's own (2D skybox paint), no source. Written from its compiled shader, same operations in
// the same order. The combo's name is a guess, 4 has no shader.
// STATIC: "STARLAYERS"		"0..4"	[ps20b]
// TARGETS: ps20 ps20b

#include "common_ps_fxc.slang"

#define g_EyePos		c[0].xyz
#define g_TopColor		c[1]
#define g_BottomColor	c[2]
#define g_FadeBias		c[3].x
#define g_HDRScale		c[4].x
#define g_SunNormal		c[5].xyz
#define g_DuskColor		c[6]
#define g_DuskSize		c[7].x
#define g_DuskPower		c[8].x
#define g_SunColor		c[9]
#define g_SunSize		c[10].x
#define g_StarFade		c[11].x
#define g_StarScale		c[12].x
#define g_StarPos		c[13].x
#define cLightScale		c[30]

DX9_SAMPLER( 0 ) Sampler2D StarSampler;

struct PS_INPUT
{
	float4 fragCoord				: SV_Position;
	float4 fog						: FOG;
	float4 worldPos					: TEXCOORD0;
};

float4 main( PS_INPUT i ) : SV_Target
{
	float3 d = normalize( i.worldPos.xyz - g_EyePos );
	float horizon = 1 - abs( d.z );

	float sunRsq = rsqrt( dot( g_SunNormal, g_SunNormal ) );
	float sunDot = ( 1.0 / sunRsq ) + -0.00100000005 >= 0 ? dot( sunRsq * g_SunNormal, d ) : 0;

	float dusk = ( horizon * 8 + sunDot ) * 0.111111112;
	float duskAmt = pow( dusk, g_DuskSize * -5 + 10 ) * g_DuskPower;

	float3 col = pow( d.z, g_FadeBias ) * ( g_TopColor.xyz - g_BottomColor.xyz ) + g_BottomColor.xyz;
	float3 withDusk = g_DuskColor.xyz * duskAmt + ( ( duskAmt * col ) * -0.5 + col );
	float sun = pow( sunDot, 1.0 / ( g_SunSize * 0.0500000007 ) );
	col = -dusk >= 0 ? col : withDusk;
	float3 withSun = g_SunColor.xyz * sun + col;
	float bSun = ( -sunDot >= 0 ? 0 : 1 ) * ( -g_SunSize >= 0 ? 0 : 1 );
	col = -bSun >= 0 ? col : withSun;
	col *= g_HDRScale;

	if ( STARLAYERS )
	{
		float u = sin( d.x ) * horizon + asin( d.x ) + g_StarPos;
		float v = sin( d.y ) * horizon + asin( d.y );
		float fade = pow( abs( d.z ), 1.0 / g_StarFade );

		float3 stars = tex2D( StarSampler, float2( u, v ) * g_StarScale ).xyz * fade + col;
		if ( STARLAYERS >= 2 )
		{
			u = u - ( g_StarPos * 0.00999999978 + 1 );
			stars = ( tex2D( StarSampler, float2( u, v ) * g_StarScale ).xyz * fade ) * 0.5 + stars;
		}
		if ( STARLAYERS >= 3 )
		{
			u = u - ( g_StarPos * 0.0199999996 + 1 );
			stars = ( tex2D( StarSampler, float2( u, v ) * g_StarScale ).xyz * fade ) * 0.75 + stars;
		}
		col = -d.z >= 0 ? col : stars;
	}

	col *= cLightScale.x;
	return dx9_output( float4( col, 1 ), i.fragCoord, i.fog );
}
