// based upon http://kaioa.com/node/91

// DYNAMIC: "NEED_BLINDMK"		"0..1"
// DYNAMIC: "NEED_ANOMYLIZE"	"0..1"
// DYNAMIC: "NEED_MONOCHROME"	"0..1"

// TARGETS: ps20 ps20b

#include "shader_constant_register_map.slang"
#include "common_ps_fxc.slang"


struct PS_INPUT
{
	float4 fragCoord				: SV_Position;
	float4 fog						: FOG;
	float4 vScreenUV				: TEXCOORD0;
};

DX9_SAMPLER( 4 ) Sampler2D FrameSampler;

#define g_vColorParms					c[1]
	#define cpu									g_vColorParms.x
	#define cpv									g_vColorParms.y
	#define am									g_vColorParms.z
	#define ayi									g_vColorParms.w


float3 rgb_from_xyz( float3 vNum )
{
	float3 vResult;
	
	vResult.r = dot( vNum, float3( 3.063218f, -1.393325f, -0.475802f ) );
    vResult.g = dot( vNum, float3( -0.969243f, 1.875966f, 0.041555f ) );
    vResult.b = dot( vNum, float3( 0.067871f, -0.228834f, 1.069251f ) );
        
    return vResult;
}

float3 xyz_from_rgb( float3 vNum )
{
	float3 vResult;

	vResult.x = dot( vNum, float3( 0.430574f, 0.341550f, 0.178325f ) );
    vResult.y = dot( vNum, float3( 0.222015f, 0.706655f, 0.071330f ) );
    vResult.z = dot( vNum, float3( 0.020183f, 0.129553f, 0.939180f ) );
	
	return vResult;
}

float3 anomylize( float3 a, float3 b )
{
	return ( ( 1.75f * b ) + a ) / 2.75f;
}

float3 monochrome( float3 r )
{
	return dot( r, float3( 0.299f, 0.587f, 0.114f ) );
}


// Written from GMod's compiled shader. Its s_rgb < 0 test only looks at r
float3 blindMK( float3 vColor )
{
	float3	c_xyz = xyz_from_rgb( vColor );
	float	sum_xyz = c_xyz.z + ( c_xyz.x + c_xyz.y );
	float2	c_uv = -( sum_xyz * sum_xyz ) >= 0 ? 0.0f : c_xyz.xy * rcp( sum_xyz );

	float	clmA = rcp( cpu - c_uv.x ) * ( cpv - c_uv.y );
	float	du = c_uv.x - cpu;
	float	clmB = ( c_uv.y - cpv ) * rcp( du );
	float	clm = du >= 0 ? clmB : clmA;

	float	clyi = c_uv.x * -clm + c_uv.y;
	float	num = ayi - clyi;
	float	inv = rcp( clm - am );
	float2	d_uv;
	d_uv.x = num * inv;
	d_uv.y = clm * d_uv.x + clyi;

	float	rdy = rcp( d_uv.y );
	float3	s_xyz;
	s_xyz.x = c_xyz.y * d_uv.x * rdy;
	s_xyz.y = c_xyz.y;
	s_xyz.z = rdy * ( c_xyz.y * ( 1.0f - ( num * inv + d_uv.y ) ) );
	float3	s_rgb = rgb_from_xyz( s_xyz );

	float3	d_xyz = float3( c_xyz.y * 0.950449228f - s_xyz.x, 0.0f, c_xyz.y * 1.08891666f - s_xyz.z );
	float3	d_rgb = rgb_from_xyz( d_xyz );

	float3	adj_rgb = s_rgb * -rcp( d_rgb ) + ( s_rgb.r >= 0 ? 1.0f : 0.0f );
	adj_rgb = -( d_rgb * d_rgb ) >= 0 ? 0.0f : adj_rgb;
	float3	adj2 = 1.0f - adj_rgb >= 0 ? adj_rgb : 0.0f;
	adj_rgb = adj_rgb >= 0 ? adj2 : 0.0f;
	float	adjust = max( max( adj_rgb.r, adj_rgb.g ), adj_rgb.b );
	return adjust * d_rgb + s_rgb;
}

float4 main( PS_INPUT i ) : SV_Target
{
	float4 vDiffuse = tex2D( FrameSampler, i.vScreenUV.xy );

//	vDiffuse = float4( 1, 0, 0, 1 );
	
	float4 vResult = vDiffuse;

if ( NEED_BLINDMK == 1 )
{
	vResult.rgb = blindMK( vResult.rgb );
}

if ( NEED_MONOCHROME == 1 )
{
	vResult.rgb = monochrome( vResult.rgb );
}

if ( NEED_ANOMYLIZE == 1 )
{
	vResult.rgb = anomylize( vDiffuse.rgb, vResult.rgb );
}

	return dx9_output( vResult, i.fragCoord, i.fog );
}
