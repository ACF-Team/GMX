// GMod's own (pp/bokeh), no source. Written from its compiled shader.
// TARGETS: ps30

#include "common_ps_fxc.slang"

#define g_TexelSize		c[0].xy
#define g_Radius		c[1].x
#define g_FocusPoint	c[2].x
#define g_FocusRadius	c[3].x

DX9_SAMPLER( 0 ) Sampler2D _Sampler;
DX9_SAMPLER( 1 ) Sampler2D _Depth;

// x, y, length
static const float3 kTaps[60] = {
	float3( 0.216499999, 0.125, 0.249994501 ),
	float3( 0, 0.25, 0.25 ),
	float3( -0.216499999, 0.125, 0.249994501 ),
	float3( -0.216499999, -0.125, 0.249994501 ),
	float3( 0, -0.25, 0.25 ),
	float3( 0.216499999, -0.125, 0.249994501 ),
	float3( 0.432999998, 0.25, 0.499989003 ),
	float3( 0, 0.5, 0.5 ),
	float3( -0.432999998, 0.25, 0.499989003 ),
	float3( -0.432999998, -0.25, 0.499989003 ),
	float3( 0, -0.5, 0.5 ),
	float3( 0.432999998, -0.25, 0.499989003 ),
	float3( 0.649500012, 0.375, 0.74998349 ),
	float3( 0, 0.75, 0.75 ),
	float3( -0.649500012, 0.375, 0.74998349 ),
	float3( -0.649500012, -0.375, 0.74998349 ),
	float3( 0, -0.75, 0.75 ),
	float3( 0.649500012, -0.375, 0.74998349 ),
	float3( 0.865999997, 0.5, 0.999978006 ),
	float3( 0, 1, 1 ),
	float3( -0.865999997, 0.5, 0.999978006 ),
	float3( -0.865999997, -0.5, 0.999978006 ),
	float3( 0, -1, 1 ),
	float3( 0.865999997, -0.5, 0.999978006 ),
	float3( 0.216299996, 0.375400007, 0.43325609 ),
	float3( -0.216999993, 0.375, 0.433259726 ),
	float3( -0.433299989, -0.00039999999, 0.433300197 ),
	float3( -0.216299996, -0.375400007, 0.43325609 ),
	float3( 0.216999993, -0.375, 0.433259726 ),
	float3( 0.433299989, 0.00039999999, 0.433300197 ),
	float3( 0.432799995, 0.500400007, 0.661601067 ),
	float3( -0.216999993, 0.625, 0.661599576 ),
	float3( -0.649800003, 0.124600001, 0.66163826 ),
	float3( -0.432799995, -0.500400007, 0.661601067 ),
	float3( 0.216999993, -0.625, 0.661599576 ),
	float3( 0.649800003, -0.124600001, 0.66163826 ),
	float3( 0.649299979, 0.625400007, 0.901507437 ),
	float3( -0.216999993, 0.875, 0.901506543 ),
	float3( -0.866299987, 0.249599993, 0.901540816 ),
	float3( -0.649299979, -0.625400007, 0.901507437 ),
	float3( 0.216999993, -0.875, 0.901506543 ),
	float3( 0.866299987, -0.249599993, 0.901540816 ),
	float3( 0.216000006, 0.625899971, 0.662122965 ),
	float3( -0.433999985, 0.5, 0.662084579 ),
	float3( -0.649999976, -0.1259, 0.662080646 ),
	float3( -0.216000006, -0.625899971, 0.662122965 ),
	float3( 0.433999985, -0.5, 0.662084579 ),
	float3( 0.649999976, 0.1259, 0.662080646 ),
	float3( 0.432500005, 0.750899971, 0.866548955 ),
	float3( -0.433999985, 0.75, 0.866519451 ),
	float3( -0.86650002, -0.000899999985, 0.866500497 ),
	float3( -0.432500005, -0.750899971, 0.866548955 ),
	float3( 0.433999985, -0.75, 0.866519451 ),
	float3( 0.86650002, 0.000899999985, 0.866500497 ),
	float3( 0.215800002, 0.876299977, 0.902480662 ),
	float3( -0.651000023, 0.625, 0.902455568 ),
	float3( -0.86680001, -0.251300007, 0.902493179 ),
	float3( -0.215800002, -0.876299977, 0.902480662 ),
	float3( 0.651000023, -0.625, 0.902455568 ),
	float3( 0.86680001, 0.251300007, 0.902493179 )
};

// per 6 taps: edge scale, and its band width (scale * 0.1)
static const float2 kRings[10] = {
	float2( 1, 0.100000001 ), float2( 1, 0.100000001 ), float2( 1, 0.100000001 ), float2( 1, 0.100000001 ),
	float2( 0.866999984, 0.0866999999 ), float2( 0.8847, 0.088469997 ), float2( 0.906499982, 0.0906499997 ),
	float2( 0.885100007, 0.0885099992 ), float2( 0.866999984, 0.0866999999 ), float2( 0.907000005, 0.0907000005 )
};

struct PS_INPUT
{
	float4 fragCoord				: SV_Position;
	float4 fog						: FOG;
	float4 texCoord					: TEXCOORD0;
};

float BlurSize( float depth )
{
	return pow( abs( depth - g_FocusPoint ), g_FocusRadius ) * g_Radius;
}

float Weight( float3 col, float size )
{
	return ( 1.0 / ( size * size + 1 ) ) * dot( col + 0.00999999978, float3( 0.212599993, 0.715200007, 0.0722000003 ) );
}

float4 main( PS_INPUT i ) : SV_Target
{
	float2 uv = i.texCoord.xy;
	float3 center = tex2D( _Sampler, uv ).rgb;
	float centerSize = BlurSize( tex2D( _Depth, uv ).x );
	float radius = centerSize + centerSize;
	float2 stepUV = radius * g_TexelSize;

	float w = max( Weight( center, radius ), 0 );
	float3 color = center * w;
	float total = w;
	for ( int k = 0; k < 60; k++ )
	{
		float2 tc = kTaps[k].xy * stepUV + uv;
		float3 col = tex2D( _Sampler, tc ).rgb;
		float s = BlurSize( tex2D( _Depth, tc ).x ) * 2;
		// d3d9's cmp, NaN takes the max
		if ( !( centerSize >= 0 ) )
			s = max( abs( radius ), s );

		float2 ring = kRings[k / 6];
		float t = saturate( ( abs( radius ) * kTaps[k].z - s * ring.x ) * ( 1.0 / ( s * ring.y ) ) );
		float m = saturate( 1 - ( t * -2 + 3 ) * ( t * t ) ) * Weight( col, s );
		m = max( m, 0 );
		color += col * m;
		total += m;
	}
	return dx9_output( float4( color * ( 1.0 / total ), 1 ), i.fragCoord, i.fog );
}
