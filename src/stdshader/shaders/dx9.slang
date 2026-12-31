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
	int4 dx9_clipMask;			// x: the ones that are on, y: 1 when they take x, y, 1 and w in place of a position
	float4 dx9_clipPlanes[8];
	float4 dx9_depth;			// x: 1 where depth is reversed, y: 1 with dx9_depthRow, z: share nearer, w: depth nearer
	float4 dx9_depthRow;		// the projection's z from w: a, b, and reversed: 1 - a, -b
	float4 dx9_air;				// how haze goes on it, what its light is multiplied by, 1 for a linear target, how far it's dithered
	float4 dx9_airPixel;		// from a pixel to the way there, one unit ahead: scale, then what's added
	float4 dx9_airRay;			// from that to where it is across the volume
	float4 dx9_airVolume;		// where the volume starts, 1 / how far it goes, its steps, how far land fades out at its edges
	float4 dx9_airShell[2];		// up in the way there times how far it is to the planet's middle, w how far the volume goes at most. Then the squares of
								// how far the air's and the ground's edges are off, how far it goes at least, 1 for a round one, else airVolume's
	float4 dx9_airLand[2];		// from the way there times how far ahead it is to a place on the map's land, -1 to 1
	float4 dx9_airSky[3];		// from the way there to around and up in the sky, w 1 / how far ahead the view ends, the horizon's dip, 1 for air like Earth's
	float4 dx9_airWorld[3];		// the same from a way in the world, w 1 for an eye that's in the air, how bright the day is,
								// how much of what water mirrors is only the sky
	float4 dx9_bend[5];			// up, east and north in the view, w how far flat land is bent, the planet's radius and how high the eye is. The sine and
								// cosine of how far north it is, and what share of the sun's and the sky's light is a planet's by day. The projection's scale and middle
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

// Flat land from high up as the planet it's a map of: x goes around it and y up to its poles. What's near the eye stays as it is
float4 dx9_bent( float4 pos )
{
	if ( dx9_bend[0].w <= 0.0 || dx9_depth.y == 0.0 || abs( pos.z - ( dx9_depthRow.x * pos.w + dx9_depthRow.y ) ) > 4e-6 * ( abs( pos.x ) + abs( pos.y ) + abs( pos.w ) ) + 0.02 )
		return pos;
	float3 v = float3( ( pos.xy + dx9_bend[4].zw * pos.w ) / dx9_bend[4].xy, pos.w );
	float3 d = float3( dot( dx9_bend[1].xyz, v ), dot( dx9_bend[2].xyz, v ), dot( dx9_bend[0].xyz, v ) );
	float share = dx9_bend[0].w * smoothstep( 0.1, 0.5, length( d ) / dx9_bend[2].w );
	if ( share <= 0.0 )
		return pos;
	// a point of the ball from the eye, without taking its radius from one nearly as long
	float r = dx9_bend[1].w + dx9_bend[2].w + d.z;
	float2 around = d.xy / dx9_bend[1].w, half_ = sin( around * 0.5 );
	half_ *= 2.0 * half_;
	float over = dx9_bend[3].y * cos( around.y ) - dx9_bend[3].x * sin( around.y );
	d = lerp( d, float3( r * over * sin( around.x ), r * ( sin( around.y ) + over * dx9_bend[3].x * half_.x ), d.z - r * ( half_.y + over * dx9_bend[3].y * half_.x ) ), share );
	v = dx9_bend[1].xyz * d.x + dx9_bend[2].xyz * d.y + dx9_bend[0].xyz * d.z;
	return float4( v.xy * dx9_bend[4].xy - dx9_bend[4].zw * v.z, dx9_depthRow.x * v.z + dx9_depthRow.y, v.z );
}

// The vs output position goes through this. d3d9 clips against the user planes in clip space,
// and samples pixels at their corner where Vulkan uses the center.
float4 dx9_position( float4 pos, out float clip[8] )
{
	pos = dx9_bent( pos );
	for ( int k = 0; k < 8; k++ )
		clip[k] = ( dx9_clipMask.x & ( 1 << k ) ) != 0 ? dot( dx9_clipMask.y != 0 ? float4( pos.xy, 1.0, pos.w ) : pos, dx9_clipPlanes[k] ) : 1.0;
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

// 1 while the alpha test is off, for spirvkills.h to see that nothing's discarded then
[vk::constant_id( 103 )] const int DX9_WHOLE = 0;

void dx9_alpha_test( float a )
{
	if ( DX9_WHOLE == 0 )
	{
		if ( dx9_alphaTest.x != 0 )
		{
			float ref = dx9_alphaRef.x;
			int func = dx9_alphaTest.x;
			bool pass = func == 1 ? false : func == 2 ? a < ref : func == 3 ? a == ref : func == 4 ? a <= ref :
				func == 5 ? a > ref : func == 6 ? a != ref : func == 7 ? a >= ref : true;
			if ( !pass )
				discard;
		}
	}
}

// What d3d9 does after a ps 3.0 shader
float4 dx9_output( float4 color )
{
	dx9_alpha_test( color.a );
	return color;
}

// 1 with an atmosphere in the view
[vk::constant_id( 100 )] const int DX9_AIR = 0;
[[vk::binding( 29, 0 )]] Sampler3D gmx_airLights;
[[vk::binding( 30, 0 )]] Sampler3D gmx_airLefts;
[[vk::binding( 31, 0 )]] Sampler2D gmx_airAround;

// air_march.glsl's Film, for the sky's table. Has to agree with that and vkdxso.cpp's air_film
float3 GmxAirFilm( float3 light )
{
	float earthly = dx9_airSky[2].w;
	light = max( light, 0.0 );
	light = 0.33 * pow( lerp( light, dot( light, 1.0 / 3.0 ).xxx, 0.1 ) / 0.27, 1.45 );
	light = 0.78 * ( 1.0 - exp( -light / 0.78 ) );
	light = ( light - 0.08 * dot( light, 1.0 / 3.0 ) ) / 0.92;
	light = max( lerp( dot( light, float3( 0.2126, 0.7152, 0.0722 ) ).xxx, light, 1.22 ), 0.0 );
	// no green between a sunset's orange and the blue over it
	float over = light.g - 0.46 * light.r - 0.54 * light.b, wide = 0.08 * max( light.r, max( light.g, light.b ) );
	light.g = max( light.g - earthly * 0.5 * ( over + sqrt( over * over + wide * wide ) ), 0.0 );
	return light;
}

// What the sky pass draws that way when nothing's in front, sky.frag's
float3 GmxAirAround( float x, float y, float z )
{
	uint w, h;
	gmx_airAround.GetDimensions( w, h );
	float dip = dx9_airSky[1].w, rows = float( h / 2 );
	float up = asin( clamp( z, -1.0, 1.0 ) ) + dip;
	// the ground under the horizon isn't what's past the end of a view that's cut short
	if ( dx9_airSky[0].w < 0.0 )
		up = max( up, 0.0 );
	float s = sqrt( up >= 0.0 ? up / ( 1.57079633 + dip ) : -up / ( 1.57079633 - dip ) ) * ( rows - 1.0 );
	float2 at = float2( atan2( y, x ) / 6.28318531, ( up >= 0.0 ? rows - 0.5 - s : rows + 0.5 + s ) / ( rows * 2.0 ) );
	return GmxAirFilm( gmx_airAround.SampleLevel( at, 0.0 ).rgb );
}

float3 GmxAirBehind( float3 way )
{
	return GmxAirAround( dot( dx9_airSky[0].xyz, way ), dot( dx9_airSky[1].xyz, way ), dot( dx9_airSky[2].xyz, way ) );
}

// What water mirrors that way in the world. Nothing under the horizon
float3 GmxAirMirrored( float3 way )
{
	way = normalize( way );
	return GmxAirAround( dot( dx9_airWorld[0].xyz, way ), dot( dx9_airWorld[1].xyz, way ), max( dot( dx9_airWorld[2].xyz, way ), 0.01 ) );
}

// What an atmosphere leaves of what's at a place in the view, its light, and how far the place goes over into behind
struct GmxAirAt
{
	float3 light, left, behind;
	float gone;
};

GmxAirAt GmxAirTo( float4 fragCoord )
{
	GmxAirAt air;
	float2 ray = fragCoord.xy * dx9_airPixel.xy + dx9_airPixel.zw;
	float away = length( float3( ray, 1.0 ) ) / fragCoord.w;
	float from = dx9_airVolume.x, over = dx9_airVolume.y;
	if ( dx9_airShell[1].w > 0.0 )
	{
		float b = dot( dx9_airShell[0].xyz, float3( ray, 1.0 ) ) / length( float3( ray, 1.0 ) ), down = max( -b, 0.0 ), outer = dx9_airShell[1].x, inner = dx9_airShell[1].y;
		from = 0.0;
		over = dx9_airShell[1].z;
		if ( outer <= 0.0 || ( b < 0.0 && b * b > outer ) )
		{
			from = outer > 0.0 ? outer / ( down + sqrt( b * b - outer ) ) : 0.0;
			over = max( ( b < 0.0 && b * b >= inner ? inner / ( down + sqrt( b * b - inner ) ) : outer > 0.0 ? down : b < 0.0 ? sqrt( max( inner, 0.0 ) ) : dx9_airShell[0].w ) - from, over );
		}
		over = 1.0 / over;
	}
	float steps = dx9_airVolume.z, x = saturate( ( away - from ) * over );
	// its steps get longer with the square of the way, straight in between
	float i = min( floor( sqrt( x ) * steps ), steps - 1.0 );
	float f = saturate( ( x * steps * steps - i * i ) / ( 2.0 * i + 1.0 ) );
	uint w, h, d;
	gmx_airLights.GetDimensions( w, h, d );
	float3 size = float3( w, h, d );
	float3 at = ( float3( saturate( ray * dx9_airRay.xy + dx9_airRay.zw ) * ( size.xy - 1.0 ), i + f ) + 0.5 ) / size;
	air.light = gmx_airLights.SampleLevel( at, 0.0 ).rgb * dx9_air.y;
	air.left = gmx_airLefts.SampleLevel( at, 0.0 ).rgb;
	// where the view or the map's land ends it goes over into what's drawn past it
	float3 way = float3( ray, 1.0 ) / fragCoord.w;
	air.behind = float3( 0.0, 0.0, 0.0 );
	air.gone = smoothstep( 0.7, 1.0, way.z * abs( dx9_airSky[0].w ) );
	if ( dx9_airVolume.w > 0.0 )
	{
		float2 land = abs( float2( dot( dx9_airLand[0].xyz, way ) + dx9_airLand[0].w, dot( dx9_airLand[1].xyz, way ) + dx9_airLand[1].w ) );
		air.gone = max( air.gone, smoothstep( 1.0 - dx9_airVolume.w, 1.0, max( land.x, land.y ) ) );
	}
	if ( air.gone > 0.0 )
		air.behind = GmxAirBehind( normalize( way ) ) * dx9_air.y;
	return air;
}

// On a linear colour of something that's there
float3 GmxAirOver( float3 color, float4 fragCoord )
{
	GmxAirAt air = GmxAirTo( fragCoord );
	return lerp( color * air.left + air.light, air.behind, air.gone );
}

// The way from a place in the view to the eye, in the world. For an eye that's in the air
float3 GmxAirToEye( float4 fragCoord )
{
	float3 way = float3( fragCoord.xy * dx9_airPixel.xy + dx9_airPixel.zw, 1.0 );
	return -normalize( dx9_airWorld[0].xyz * dot( dx9_airSky[0].xyz, way ) + dx9_airWorld[1].xyz * dot( dx9_airSky[1].xyz, way ) +
		dx9_airWorld[2].xyz * dot( dx9_airSky[2].xyz, way ) );
}

// How much of what water mirrors there is only the sky
float GmxWaterFar( float4 fragCoord )
{
	float away = length( float3( fragCoord.xy * dx9_airPixel.xy + dx9_airPixel.zw, 1.0 ) ) / fragCoord.w;
	return max( dx9_airWorld[2].w, smoothstep( 8192.0, 16384.0, away ) );
}

// How bright a cubemap is to be, which was taken by day
float GmxEnvLight()
{
	return DX9_AIR != 0 ? dx9_airWorld[1].w : 1.0;
}

// An atmosphere's haze on what's drawn, by how far it is from the eye. Has to agree with vkdxso.cpp's gmx_air
float3 GmxAir( float4 color, float4 fragCoord )
{
	int mode = int( dx9_air.x );
	if ( mode == 0 )
		return color.rgb;
	GmxAirAt air = GmxAirTo( fragCoord );
	float3 light = air.light, left = air.left, behind = air.behind;
	float gone = air.gone;
	float3 c = dx9_air.z != 0.0 ? color.rgb : pow( max( color.rgb, 0.0 ), 2.2 );
	if ( mode == 1 )
		c = lerp( c * left + light, behind, gone );
	else if ( mode == 2 )
		c *= left * ( 1.0 - gone );
	else if ( mode == 3 )
		c = lerp( c * left + light * color.a, behind * color.a, gone );
	else
	{
		left.g *= 1.0 - gone;
		// what it does shows less the more haze is in front of it, on something as bright as ground
		float none = mode == 4 ? 1.0 : mode == 5 ? 0.5 : 0.0;
		float seen = left.g * 0.25 / max( left.g * 0.25 + light.g, 1e-6 );
		return lerp( float3( none, none, none ), color.rgb, seen );
	}
	c = dx9_air.z != 0.0 ? c : pow( max( c, 0.0 ), 1.0 / 2.2 );
	if ( dx9_air.w != 0.0 )
	{
		float3 slope = dx9_air.z != 0.0 ? max( 2.2 * pow( max( c, 0.0 ), 0.545 ), 0.0774 ) : float3( 1.0, 1.0, 1.0 );
		c += ( frac( 52.9829189 * frac( dot( fragCoord.xy, float2( 0.06711056, 0.00583715 ) ) ) ) - 0.5 ) * dx9_air.w * ( 1.0 - left.g ) * slope;
	}
	return c;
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
	if ( DX9_AIR != 0 )
		color.rgb = GmxAir( color, fragCoord );
	return color;
}

#endif

#endif
