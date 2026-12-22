// What native shaders share with the translated ones, has to agree with vkdxso.h.
// Constant blocks, the per draw state, sampler bindings, and what d3d9 does around a shader.

#ifndef DX9_SLANG
#define DX9_SLANG

#if defined( SHADER_MODEL_VS_2_0 ) || defined( SHADER_MODEL_VS_3_0 )
#define DX9_VERTEX_SHADER 1
#endif

// for code that branches on the shader model outside the preprocessor
#if defined( SHADER_MODEL_VS_3_0 ) || defined( SHADER_MODEL_PS_3_0 )
#define DX9_SM3 1
#else
#define DX9_SM3 0
#endif

// c#, i# and b# registers
#ifdef DX9_VERTEX_SHADER
[[vk::binding( 0, 0 )]] cbuffer VSConsts
{
	float4 c[256];
	int4 cInt[16];
	uint4 cBool[4];
};
#define DX9_SAMPLER( n ) [[vk::binding( 19 + ( n ), 0 )]]
#else
[[vk::binding( 1, 0 )]] cbuffer PSConsts
{
	float4 c[224];
	int4 cInt[16];
	uint4 cBool[4];
};
#define DX9_SAMPLER( n ) [[vk::binding( 3 + ( n ), 0 )]]
#endif

#define DX9_BOOL( n ) ( cBool[( n ) / 4][( n ) % 4] != 0 )

// d3d9 sampling. tex1D reads a 2d texture, fxc puts t in both coords
float4 tex1D( Sampler2D s, float t ) { return s.Sample( float2( t, t ) ); }
float4 tex2D( Sampler2D s, float2 t ) { return s.Sample( t ); }
float4 tex2Dproj( Sampler2D s, float4 t ) { return s.Sample( t.xy / t.w ); }
float4 tex2Dlod( Sampler2D s, float4 t ) { return s.SampleLevel( t.xy, t.w ); }
float4 tex2Dbias( Sampler2D s, float4 t ) { return s.SampleBias( t.xy, t.w ); }
float4 tex2Dgrad( Sampler2D s, float2 t, float2 dx, float2 dy ) { return s.SampleGrad( t, dx, dy ); }
float4 texCUBE( SamplerCube s, float3 t ) { return s.Sample( t ); }
float4 tex3D( Sampler3D s, float3 t ) { return s.Sample( t ); }

// A sampler a depth texture can sit on. d3d9 compares against the coordinate's z when one does.
// The generator compiles the shader with a depth texture there and without, DX9_DEPTH_SAMPLERS
// has the register when it's depth. Only one per shader.
#ifndef DX9_DEPTH_SAMPLERS
#define DX9_DEPTH_SAMPLERS 0
#endif

#if DX9_DEPTH_SAMPLERS
typedef Sampler2DShadow DepthSampler2D;
#else
typedef Sampler2D DepthSampler2D;
#endif

#define DX9_DEPTH_SAMPLER( n, name ) DX9_SAMPLER( n ) DepthSampler2D name;

float4 tex2Dproj( Sampler2DShadow s, float4 t ) { return s.SampleCmp( t.xy / t.w, t.z / t.w ).xxxx; }

// fxc leaves z as whatever the register had, only ATI's paths do this and they bind colour depth
float4 tex2D( Sampler2DShadow s, float2 t ) { return s.SampleCmp( t, 0 ).xxxx; }

[[vk::binding( 2, 0 )]] cbuffer DX9State
{
	float4 dx9_halfPixel;
	float4 dx9_fogColor;
	float4 dx9_fogParams;		// start, end, density, 1 / ( end - start )
	int4 dx9_fogMode;			// x: 0 off, 1 vertex fog, 2 table fog; y: table D3DFOGMODE; z: table uses w
	int4 dx9_alphaTest;			// x: D3DCMPFUNC or 0 when off
	float4 dx9_alphaRef;
	int4 dx9_clipMask;
	float4 dx9_clipPlanes[8];
	float4 dx9_depth;			// x: 1 where depth is reversed, y: 1 with dx9_depthRow, z: share nearer, w: depth nearer
	float4 dx9_depthRow;		// the projection's z from w: a, b, and reversed: 1 - a, -b
};

// HLSL matrices are column major, each register is a column
float4x4 Dx9Matrix4x4( int reg )
{
	return transpose( float4x4( c[reg], c[reg + 1], c[reg + 2], c[reg + 3] ) );
}

float4x3 Dx9Matrix4x3( int reg )
{
	return transpose( float3x4( c[reg], c[reg + 1], c[reg + 2] ) );
}

// float4 x[n] : register( cN ), static const Dx9ConstArray x = { N };
struct Dx9ConstArray
{
	int reg;
	__subscript( int n ) -> float4
	{
		get { return c[reg + n]; }
	}
};

// what HLSL's ( float3x3 ) cast of a bigger matrix does
float3x3 Dx9Upper3x3( float4x3 m ) { return float3x3( m[0], m[1], m[2] ); }
float3x3 Dx9Upper3x3( float4x4 m ) { return float3x3( m[0].xyz, m[1].xyz, m[2].xyz ); }

// mul the way fxc writes it, a dp4 per register for vector * matrix and mads down the columns for
// matrix * vector. The driver rounds a real matrix multiply differently and edges move.
float4 dx_mtx_mul( float4 v, float4x4 m ) { float4x4 t = transpose( m ); return float4( dot( v, t[0] ), dot( v, t[1] ), dot( v, t[2] ), dot( v, t[3] ) ); }
float3 dx_mtx_mul( float4 v, float4x3 m ) { float3x4 t = transpose( m ); return float3( dot( v, t[0] ), dot( v, t[1] ), dot( v, t[2] ) ); }
float3 dx_mtx_mul( float3 v, float3x3 m ) { float3x3 t = transpose( m ); return float3( dot( v, t[0] ), dot( v, t[1] ), dot( v, t[2] ) ); }
float4 dx_mtx_mul( float4x4 m, float4 v ) { float4x4 t = transpose( m ); return t[0] * v.x + t[1] * v.y + t[2] * v.z + t[3] * v.w; }
float3 dx_mtx_mul( float3x3 m, float3 v ) { float3x3 t = transpose( m ); return t[0] * v.x + t[1] * v.y + t[2] * v.z; }
float4x4 dx_mtx_mul( float4x4 a, float4x4 b ) { return mul( a, b ); }
#define mul( a, b ) dx_mtx_mul( a, b )

// d3d9 multiplies the legacy way, zero times anything is zero
float dx_mul( float a, float b )
{
	return a == 0.0 || b == 0.0 ? 0.0 : a * b;
}

// and its log takes the absolute value
float dx_pow( float x, float y ) { return exp2( dx_mul( y, log2( abs( x ) ) ) ); }
float2 dx_pow( float2 x, float2 y ) { return float2( dx_pow( x.x, y.x ), dx_pow( x.y, y.y ) ); }
float3 dx_pow( float3 x, float3 y ) { return float3( dx_pow( x.x, y.x ), dx_pow( x.y, y.y ), dx_pow( x.z, y.z ) ); }
float4 dx_pow( float4 x, float4 y ) { return float4( dx_pow( x.x, y.x ), dx_pow( x.y, y.y ), dx_pow( x.z, y.z ), dx_pow( x.w, y.w ) ); }
#define pow( x, y ) dx_pow( x, y )

// fxc turns pow with a whole number exponent into muls, the sign stays
float dx_pow4( float x ) { float x2 = x * x; return x2 * x2; }
float dx_pow5( float x ) { return x * dx_pow4( x ); }

// nrm is x * rsq( dot ), so a zero vector stays zero instead of nan
float2 dx_normalize( float2 v ) { float d = dot( v, v ); return d == 0.0 ? 0.0 : v * rsqrt( d ); }
float3 dx_normalize( float3 v ) { float d = dot( v, v ); return d == 0.0 ? 0.0 : v * rsqrt( d ); }
float4 dx_normalize( float4 v ) { float d = dot( v, v ); return d == 0.0 ? 0.0 : v * rsqrt( d ); }
#define normalize( v ) dx_normalize( v )

// fxc's sin and cos. It wraps into [-pi, pi), a scalar then goes to sincos and a vector to this polynomial.
float dx_wrap( float x, float offset ) { return frac( x * 0.159154937 + offset ) * 6.28318548 - 3.14159274; }

float dx_cos_poly( float t )
{
	float t2 = t * t;
	return ( ( ( ( t2 * -2.52398507e-7 + 2.47609005e-5 ) * t2 + -0.00138883968 ) * t2 + 0.0416666418 ) * t2 + -0.5 ) * t2 + 1.0;
}

float dx_sin_v( float x ) { return dx_cos_poly( dx_wrap( x, 0.25 ) ); }
float dx_cos_v( float x ) { return dx_cos_poly( dx_wrap( x, 0.5 ) ); }

float dx_sin( float x ) { return sin( dx_wrap( x, 0.5 ) ); }
float2 dx_sin( float2 x ) { return float2( dx_sin_v( x.x ), dx_sin_v( x.y ) ); }
float3 dx_sin( float3 x ) { return float3( dx_sin_v( x.x ), dx_sin_v( x.y ), dx_sin_v( x.z ) ); }
float4 dx_sin( float4 x ) { return float4( dx_sin_v( x.x ), dx_sin_v( x.y ), dx_sin_v( x.z ), dx_sin_v( x.w ) ); }
float dx_cos( float x ) { return cos( dx_wrap( x, 0.5 ) ); }
float2 dx_cos( float2 x ) { return float2( dx_cos_v( x.x ), dx_cos_v( x.y ) ); }
float3 dx_cos( float3 x ) { return float3( dx_cos_v( x.x ), dx_cos_v( x.y ), dx_cos_v( x.z ) ); }
float4 dx_cos( float4 x ) { return float4( dx_cos_v( x.x ), dx_cos_v( x.y ), dx_cos_v( x.z ), dx_cos_v( x.w ) ); }
#define sin( x ) dx_sin( x )
#define cos( x ) dx_cos( x )

// fxc's acos and asin, a polynomial times sqrt( 1 - |x| ) with the sign put back after
float dx_acos( float x )
{
	float a = abs( x );
	float r = ( ( ( a * -0.0187292993 + 0.0742610022 ) * a + -0.212114394 ) * a + 1.57072878 ) * ( 1.0 / rsqrt( 1 - a ) );
	return ( r * -2 + 3.14159274 ) * ( x >= 0 ? 0 : 1 ) + r;
}
float dx_asin( float x ) { return 1.57079637 - dx_acos( x ); }
float2 dx_acos( float2 x ) { return float2( dx_acos( x.x ), dx_acos( x.y ) ); }
float3 dx_acos( float3 x ) { return float3( dx_acos( x.x ), dx_acos( x.y ), dx_acos( x.z ) ); }
float2 dx_asin( float2 x ) { return float2( dx_asin( x.x ), dx_asin( x.y ) ); }
float3 dx_asin( float3 x ) { return float3( dx_asin( x.x ), dx_asin( x.y ), dx_asin( x.z ) ); }
#define acos( x ) dx_acos( x )
#define asin( x ) dx_asin( x )

// fxc's smoothstep, Valve calls it with the edges swapped and GLSL's is undefined there
float dx_smoothstep( float a, float b, float x )
{
	float t = saturate( ( x - a ) * ( 1.0 / ( b - a ) ) );
	return ( t * -2.0 + 3.0 ) * ( t * t );
}
float2 dx_smoothstep( float2 a, float2 b, float2 x ) { return float2( dx_smoothstep( a.x, b.x, x.x ), dx_smoothstep( a.y, b.y, x.y ) ); }
float3 dx_smoothstep( float3 a, float3 b, float3 x ) { return float3( dx_smoothstep( a.x, b.x, x.x ), dx_smoothstep( a.y, b.y, x.y ), dx_smoothstep( a.z, b.z, x.z ) ); }
float4 dx_smoothstep( float4 a, float4 b, float4 x ) { return float4( dx_smoothstep( a.x, b.x, x.x ), dx_smoothstep( a.y, b.y, x.y ), dx_smoothstep( a.z, b.z, x.z ), dx_smoothstep( a.w, b.w, x.w ) ); }
#define smoothstep( a, b, x ) dx_smoothstep( a, b, x )

#ifdef DX9_VERTEX_SHADER

// Clip z for a depth buffer that's 1 at the near plane. w - z has lost the far end's digits by the time it's here,
// so a z the projection made comes from w again. A shader's own z, as a sky's at the far plane, stays its own.
float dx9_reverse( float4 pos )
{
	float z = pos.w - pos.z;
	if ( dx9_depth.y != 0.0 && pos.w > 4.0 * dx9_depthRow.w && abs( pos.z - ( dx9_depthRow.x * pos.w + dx9_depthRow.y ) ) <= 4e-6 * pos.w + 0.02 )
		z = dx9_depthRow.z * pos.w + dx9_depthRow.w;
	// a decal's bias in depth is a longer way the further it is
	float most = abs( z ) / 1024.0;
	return z + z * dx9_depth.z + clamp( dx9_depth.w * pos.w, -most, most );
}

// The vs output position goes through this. d3d9 clips against the user planes in clip space,
// and samples pixels at their corner where Vulkan uses the center.
float4 dx9_position( float4 pos, out float clip[8] )
{
	for ( int k = 0; k < 8; k++ )
		clip[k] = ( dx9_clipMask.x & ( 1 << k ) ) != 0 ? dot( pos, dx9_clipPlanes[k] ) : 1.0;
	pos.xy += dx9_halfPixel.xy * pos.w;
	if ( dx9_depth.x != 0.0 )
		pos.z = dx9_reverse( pos );
	return pos;
}

// vs 2.x COLOR outputs go through this, d3d9 saturates them
float4 dx9_color( float4 c )
{
	return DX9_SM3 ? c : saturate( c );
}

#else

// A ps depth output goes through this
float dx9_depth_output( float z ) { return dx9_depth.x != 0.0 ? 1.0 - z : z; }

void dx9_alpha_test( float a )
{
	if ( dx9_alphaTest.x == 0 )
		return;
	float ref = dx9_alphaRef.x;
	int func = dx9_alphaTest.x;
	bool pass = func == 1 ? false : func == 2 ? a < ref : func == 3 ? a == ref : func == 4 ? a <= ref :
		func == 5 ? a > ref : func == 6 ? a != ref : func == 7 ? a >= ref : true;
	if ( !pass )
		discard;
}

// What d3d9 does after a ps 3.0 shader
float4 dx9_output( float4 color )
{
	dx9_alpha_test( color.a );
	return color;
}

// ps 2.x gets fixed function fog on top, 3.0 doesn't. fragCoord is SV_Position, its w is 1 / w like GLSL's.
float4 dx9_output( float4 color, float4 fragCoord, float4 vFog )
{
	dx9_alpha_test( color.a );
	if ( !DX9_SM3 && dx9_fogMode.x != 0 )
	{
		float f;
		if ( dx9_fogMode.x == 1 )
		{
			f = vFog.x;
		}
		else
		{
			float d = dx9_fogMode.z != 0 ? 1.0 / fragCoord.w : fragCoord.z;
			f = dx9_fogMode.y == 3 ? ( dx9_fogParams.y - d ) * dx9_fogParams.w : dx9_fogMode.y == 1 ? exp( -d * dx9_fogParams.z ) : exp( -( d * dx9_fogParams.z ) * ( d * dx9_fogParams.z ) );
		}
		color.rgb = lerp( dx9_fogColor.rgb, color.rgb, saturate( f ) );
	}
	return color;
}

#endif

#endif
