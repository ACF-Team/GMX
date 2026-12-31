// Water's surface over what's under it (vkwater.cpp). In HLSL and not GLSL: glslang takes it too, and it's what shaders for the
// game are written in.
// An artist's own look comes after the first part, which is all it knows of. What's in that part stays as it is: a map's shader is
// compiled with it on each player's machine, years later too. More can be added

#define GMX_WATER 1

// What there is to know of the water at a pixel. Lengths are in units, colours are linear and 1 is as bright as the screen gets
struct Water
{
	float3 toEye;		// one unit long, as the others here are
	float3 up;
	float3 normal;		// with its ripples
	float3 surface;		// and without: up where it's level
	float3 flow;		// which way it goes along that, units a second
	float rough;		// how steep the slopes are that are too small to see here
	float away;			// from the eye
	float depth;		// straight down to what's under it, and 0 where that comes up through it
	float edge;			// 0 there, 1 from $gmx_liquidedge on
	float foam;			// how much of it the usual foam covers
	float time;			// in seconds, from 0 again after an hour
	float2 pixel;		// on the screen
	float2 screen;		// the same, 0 to 1 across the view
	float3 sun;			// the way to it
	float3 sunlight;	// on something that faces it, less in a shadow
	float3 light;		// on something flat, the sky's too
	float3 color;		// the material's
	float3 clear;
	float3 tint;
	float3 foamColor;
	float reflection;
	float glint;
};

// What's under it, moved as that normal bends it, and how deep it is there
float3 Behind( Water w, float3 normal );
float DepthBehind( Water w, float3 normal );
// What it mirrors with that normal: what's on the screen, else the sky
float3 Mirrored( Water w, float3 normal );
// How much of what gets to the eye it mirrors, and not lets through
float Fresnel( Water w, float3 normal );
float3 Sky( float3 way );
// The air between the eye and the water, over a colour of its own. What's behind it and what it mirrors have it already
float3 Hazed( Water w, float3 color );
// Where a texture is that goes once over so many units, lying on the water. It stays where it is as the eye moves. Another size
// is another Tile(): one that's multiplied jumps
float2 Tile( Water w, float wide );
// The usual look, for one that only changes some of it
float4 Usual( Water w );

// The material's $basetexture, $texture1 to $texture3, and $c0_x to $c3_w
[[vk::binding( 15 )]] Texture2D basetexture;
[[vk::binding( 16 )]] Texture2D texture1;
[[vk::binding( 17 )]] Texture2D texture2;
[[vk::binding( 18 )]] Texture2D texture3;
static float4 c0, c1, c2, c3;
[[vk::binding( 26 )]] SamplerState wrapped;

float4 tex2D( Texture2D from, float2 at ) { return from.Sample( wrapped, at ); }
float4 tex2Dlod( Texture2D from, float4 at ) { return from.SampleLevel( wrapped, at.xy, at.w ); }
float4 tex2Dbias( Texture2D from, float4 at ) { return from.SampleBias( wrapped, at.xy, at.w ); }
float4 tex2Dgrad( Texture2D from, float2 at, float2 x, float2 y ) { return from.SampleGrad( wrapped, at, x, y ); }

#ifdef ARTIST
//ARTIST
#endif

struct SunAt
{
	float4 direction;		// xyz towards the sun, w 1 while its cascades are bound
	float4 color;
	float4 cascades[12];
	float4 texel;
	float4 mode;
	float4 engineSun;
	float4 quality;
	float4 sky;
	float4 ground;
};

[[vk::binding( 0 )]] cbuffer View
{
	float4 view_across;		// the view's own ways in the world, w its half size one unit ahead
	float4 view_up;
	float4 view_ahead;
	float4 view_middle;		// xy where ahead is in it, zw 1 / the size of the picture of what's behind
	float4 view_port;		// its corner and size, in pixels
	float4 view_depths;		// how far ahead a depth is: x / ( depth - y ), endless from z on. w how many samples it has
	float4 view_light;		// x what colours are multiplied by, y 1 for linear ones, z how far they're dithered, w the time in seconds
	float4 view_ground[3];	// two ways along flat water and up from it, w where the eye is in the frame
	float4 view_surface;	// x how high the water is over the eye, where y is 0. Else its own depth is there to go by
	float4 view_depthRow;
	float4 view_quality;	// x how many steps the way to what it mirrors on the screen is gone in at most, 0 for none, y what the engine's mirror is to be multiplied by,
							// z where the sky's from without an atmosphere, 1 a cubemap and 2 painted, w what a cubemap is to be multiplied by
	float4 view_paint[5];	// g_sky_ps2x.slang's
	float4 view_air, view_airPixel, view_airRay, view_airVolume;	// vkdxso.h's DxsoState_t's
	float4 view_airShell[2], view_airLand[2], view_airSky[3], view_airWorld[3];
	float4 view_bend[5];
	SunAt sun;
};

[[vk::binding( 1 )]] cbuffer Material
{
	float4 water_color;		// GmxWaterLook's
	float4 water_clear;
	float4 water_ripples;
	float4 water_tint;
	float4 water_foamColor;
	float4 water_foam;
	float4 water_spare[2];
	float4 water_ripple[4];	// waterplaces.h's
	float4 water_foamAt[3];
	float4 water_places;
	float4 water_patches;
	int4 water_has;			// what of its textures there is
	float4 water_numbers[4];	// $c0_x to $c3_w
	uint4 water_flows[432];	// waterplaces.h's WaterFlows_t
};

#ifdef VERTEX

struct Out
{
	float4 at : SV_Position;
	float3 place : TEXCOORD0;
	float4 flow : TEXCOORD1;	// GmxWaterCorner's, its share, and how much of it is drawn over another water
	float3 slope : TEXCOORD2;	// and how far another water's surface is over it
};

// dx9.slang's dx9_bent, of a place's way across, up and ahead in the view
float3 Bent( float3 v )
{
	if ( view_bend[0].w <= 0.0 )
		return v;
	float3 d = float3( dot( view_bend[1].xyz, v ), dot( view_bend[2].xyz, v ), dot( view_bend[0].xyz, v ) );
	const float share = view_bend[0].w * smoothstep( 0.1, 0.5, length( d ) / view_bend[2].w );
	if ( share <= 0.0 )
		return v;
	const float r = view_bend[1].w + view_bend[2].w + d.z;
	const float2 around = d.xy / view_bend[1].w;
	float2 half_ = sin( around * 0.5 );
	half_ *= 2.0 * half_;
	const float over = view_bend[3].y * cos( around.y ) - view_bend[3].x * sin( around.y );
	d = lerp( d, float3( r * over * sin( around.x ), r * ( sin( around.y ) + over * view_bend[3].x * half_.x ), d.z - r * ( half_.y + over * view_bend[3].y * half_.x ) ), share );
	return view_bend[1].xyz * d.x + view_bend[2].xyz * d.y + view_bend[0].xyz * d.z;
}

void Put( inout Out o, float3 place )
{
	o.place = place;
	const float3 v = Bent( float3( dot( view_across.xyz, place ), dot( view_up.xyz, place ), dot( view_ahead.xyz, place ) ) );
	o.at = float4( v.xy / float2( view_across.w, view_up.w ) - view_middle.xy * v.z, view_depthRow.x * v.z + view_depthRow.y, v.z );
}

#ifdef MESH

Out main( [[vk::location( 0 )]] float4 place : TEXCOORD0, [[vk::location( 1 )]] float3 flow : TEXCOORD1, [[vk::location( 2 )]] float3 slope : TEXCOORD2, [[vk::location( 3 )]] float4 offset : TEXCOORD3, [[vk::location( 4 )]] float faster : TEXCOORD4, [[vk::location( 5 )]] float shown : TEXCOORD5 )
{
	Out o;
	o.flow = float4( flow.z < -0.5 ? flow.xy : flow.xy * faster, flow.z, shown );
	o.slope = float3( slope.xy, slope.z + offset.w * ( 1.0 - saturate( flow.z ) ) );
	Put( o, place.xyz + offset.xyz + float3( 0.0, 0.0, max( flow.z, 0.0 ) * offset.w ) );
	return o;
}

#else

// Exact at its other end as well, where the next piece starts
float2 Between( float2 a, float2 b, float share )
{
	return share == 1.0 ? b : a + ( b - a ) * share;
}

// ends: the corners at its lower end, then at its upper one from the same side on. more: its height, and in how many parts it is each way
Out main( uint vertex : SV_VertexID, [[vk::location( 0 )]] float4 corners01 : TEXCOORD0, [[vk::location( 1 )]] float4 corners23 : TEXCOORD1, [[vk::location( 2 )]] float2 more : TEXCOORD2 )
{
	const int corner = int( vertex % 6 ), part = int( vertex / 6 ), parts = int( more.y );
	const float2 from = float2( part % parts, part / parts );
	const float2 share = ( from + float2( corner == 1 || corner == 2 || corner == 4 ? 1.0 : 0.0, corner == 2 || corner == 4 || corner == 5 ? 1.0 : 0.0 ) ) / float( parts );
	Out o;
	o.flow = float4( 0.0, 0.0, 0.0, 1.0 );
	o.slope = float3( 0.0, 0.0, -1.0 );
	Put( o, float3( Between( Between( corners01.xy, corners01.zw, share.x ), Between( corners23.zw, corners23.xy, share.x ), share.y ), more.x ) );
	return o;
}

#endif

#elif defined( FOAM )

// Foam, once, and it repeats: threads of it around holes of a few sizes. There's foam where it's over a number, less the higher
// that is. g is a slow noise for how much there is

[[vk::binding( 24 )]] [[spv::format_rgba8]] RWTexture2D<float4> foamMade;

float2 Random( int2 cell, int cells, uint seed )
{
	const int2 c = ( cell % cells + cells ) % cells;
	uint3 v = uint3( c, seed ) * 1664525u + 1013904223u;
	v.x += v.y * v.z;
	v.y += v.z * v.x;
	v.z += v.x * v.y;
	v ^= v >> 16u;
	v.x += v.y * v.z;
	v.y += v.z * v.x;
	return float2( v.xy >> 8u ) / 16777216.0;
}

// How near it is to the line between the two nearest points of a cell's each
float Threads( float2 p, int cells, uint seed )
{
	p *= float( cells );
	const int2 i = int2( floor( p ) );
	float first = 9.0, second = 9.0;
	for ( int y = -1; y <= 1; y++ )
	{
		for ( int x = -1; x <= 1; x++ )
		{
			const int2 o = int2( x, y );
			const float d = length( float2( i + o ) + Random( i + o, cells, seed ) - p );
			second = min( second, max( first, d ) );
			first = min( first, d );
		}
	}
	return saturate( 1.0 - ( second - first ) * 1.6 );
}

// How far off the nearest is, 0 to 1
float Nearest( float2 p, int cells, uint seed )
{
	p *= float( cells );
	const int2 i = int2( floor( p ) );
	float first = 1.0;
	for ( int y = -1; y <= 1; y++ )
	{
		for ( int x = -1; x <= 1; x++ )
			first = min( first, length( float2( i + int2( x, y ) ) + Random( i + int2( x, y ), cells, seed ) - p ) );
	}
	return first;
}

float Slow( float2 p, int cells, uint seed )
{
	p *= float( cells );
	const int2 i = int2( floor( p ) );
	float2 f = p - float2( i );
	f *= f * ( 3.0 - 2.0 * f );
	return lerp( lerp( Random( i, cells, seed ).x, Random( i + int2( 1, 0 ), cells, seed ).x, f.x ), lerp( Random( i + int2( 0, 1 ), cells, seed ).x, Random( i + int2( 1, 1 ), cells, seed ).x, f.x ), f.y );
}

[numthreads( 8, 8, 1 )]
void main( uint3 at : SV_DispatchThreadID )
{
	uint w, h;
	foamMade.GetDimensions( w, h );
	float2 p = ( float2( at.xy ) + 0.5 ) / float2( w, h );
	const float slow = Slow( p, 4, 1u ) * 0.6 + Slow( p, 8, 2u ) * 0.3 + Slow( p, 16, 3u ) * 0.1;
	// drawn out here and there
	p += 0.035 * float2( Slow( p, 8, 4u ), Slow( p, 8, 5u ) ) + 0.014 * float2( Slow( p, 32, 6u ), Slow( p, 32, 7u ) ) + 0.004 * float2( Slow( p, 96, 17u ), Slow( p, 96, 18u ) );
	// uneven: thick where threads meet, thin or gone elsewhere, with bubbles in between
	const float uneven = Slow( p, 23, 11u ), fine = Slow( p, 90, 12u ) * 0.6 + Slow( p, 180, 13u ) * 0.4;
	const float large = Threads( p, 11, 8u ), middle = Threads( p, 26, 9u ), small_ = Threads( p, 61, 10u );
	const float bubbles = pow( saturate( 1.0 - 2.4 * Nearest( p, 74, 14u ) ), 0.7 ) * step( 0.45, Slow( p, 40, 15u ) );
	float threads = max( pow( large, lerp( 1.2, 5.0, uneven ) ), 0.9 * pow( middle, lerp( 5.0, 1.4, uneven ) ) );
	threads = max( threads, 0.75 * small_ * small_ * smoothstep( 0.35, 0.75, Slow( p, 17, 16u ) ) );
	threads = max( threads, 0.6 * bubbles );
	foamMade[at.xy] = float4( saturate( threads * ( 0.45 + 0.75 * fine ) * 0.8 + slow * 0.3 ), slow, 0.0, 1.0 );
}

#else

// What's drawn so far
[[vk::binding( 2 )]] Texture2D behind;
#ifdef SAMPLES
[[vk::binding( 3 )]] Texture2DMS<float> depth;
#else
[[vk::binding( 3 )]] Texture2D<float> depth;
#endif
[[vk::binding( 4 )]] Texture3D airLights;
[[vk::binding( 5 )]] Texture3D airLefts;
[[vk::binding( 6 )]] Texture2D airAround;		// with far clouds, for what water mirrors
[[vk::binding( 31 )]] Texture2D airBehind;		// without
[[vk::binding( 7 )]] Texture2D<float> cascade0;
[[vk::binding( 8 )]] Texture2D<float> cascade1;
[[vk::binding( 9 )]] Texture2D<float> cascade2;
[[vk::binding( 10 )]] Texture2D<float> cascade3;
[[vk::binding( 11 )]] Texture2D normals;
[[vk::binding( 12 )]] Texture2D moreNormals;
[[vk::binding( 13 )]] Texture2D foams;
[[vk::binding( 19 )]] TextureCube skyCube;
[[vk::binding( 14 )]] Texture2D mirrorView;		// the engine's, upside down
// Half as big: what's drawn over the water times how much of it there is where that isn't the sky, w that much, and the nearest of it
[[vk::binding( 20 )]] Texture2D mirror;
[[vk::binding( 21 )]] Texture2D<float> mirrorNearness;
// And all that isn't the sky, the same way
[[vk::binding( 22 )]] Texture2D soft;
[[vk::binding( 27 )]] SamplerState clamped;
[[vk::binding( 28 )]] SamplerState aroundOnce;
[[vk::binding( 29 )]] SamplerComparisonState compared;

// False for level water in pieces, whose shader has nothing for this in it
[[vk::constant_id( 0 )]] const bool flows = true;

static const float PI = 3.14159265;
// How wide a unit of water blurs what's under it
static const float SOFTENS = 0.03;
static const float SQUARE = 4096.0;

float Grain( float2 pixel )
{
	return frac( 52.9829189 * frac( dot( pixel, float2( 0.06711056, 0.00583715 ) ) ) );
}

// 1 / how far ahead what's drawn is there, 0 for nothing. A straight way through the view changes it evenly
float NearnessAt( int2 pixel, int sample_ )
{
	pixel = clamp( pixel, int2( view_port.xy ), int2( view_port.xy + view_port.zw ) - 1 );
#ifdef SAMPLES
	const float d = depth.Load( pixel, sample_ );
#else
	const float d = depth.Load( int3( pixel, 0 ) );
#endif
	const float nearness = ( d - view_depths.y ) / view_depths.x;
	return nearness * view_depths.z > 1.0 ? nearness : 0.0;
}

#ifdef SAMPLES
// A sample lies beside its pixel's middle, where the water is worked out: what to multiply its nearness by to compare the two.
// Water's own changes evenly over the screen. The places are the usual ones of 2, 4 and 8
float InMiddle( float nearness, int sample_ )
{
	static const float2 places[14] = { float2( 4, 4 ), float2( -4, -4 ), float2( -2, -6 ), float2( 6, -2 ), float2( -6, 2 ), float2( 2, 6 ), float2( 1, -3 ),
		float2( -1, 3 ), float2( 5, 1 ), float2( -3, -5 ), float2( -5, 5 ), float2( -7, -1 ), float2( 3, 7 ), float2( 7, -7 ) };
	const int count = int( view_depths.w ), first = count == 2 ? 0 : count == 4 ? 2 : count == 8 ? 6 : -1;
	return first < 0 ? 1.0 : nearness / max( nearness + dot( places[first + sample_] / 16.0, float2( ddx( nearness ), ddy( nearness ) ) ), nearness * 0.1 );
}
#endif

// The view's own way through a pixel, one unit ahead
float2 WayAhead( float2 pixel )
{
	const float2 flat_ = ( pixel - view_port.xy ) / view_port.zw * float2( 2.0, -2.0 ) + float2( -1.0, 1.0 );
	return ( flat_ + view_middle.xy ) * float2( view_across.w, view_up.w );
}

#ifdef MIRROR_LESS

[[vk::binding( 23 )]] [[spv::format_r32f]] RWTexture2D<float> mirrorNearnessMade;

// The nearest of four, and of what's left over at an odd edge
[numthreads( 8, 8, 1 )]
void main( uint3 at : SV_DispatchThreadID )
{
	uint w, h, W, H;
	mirrorNearnessMade.GetDimensions( w, h );
	mirrorNearness.GetDimensions( W, H );
	if ( at.x >= w || at.y >= h )
		return;
	const int2 first = int2( at.xy ) * 2, end = int2( at.x == w - 1 ? int( W ) : first.x + 2, at.y == h - 1 ? int( H ) : first.y + 2 );
	float most = 0.0;
	for ( int y = first.y; y < end.y; y++ )
	{
		for ( int x = first.x; x < end.x; x++ )
			most = max( most, mirrorNearness.Load( int3( x, y, 0 ) ) );
	}
	mirrorNearnessMade[at.xy] = most;
}

#elif defined( MIRROR )

[[vk::binding( 23 )]] [[spv::format_r32f]] RWTexture2D<float> mirrorNearnessMade;
[[vk::binding( 24 )]] [[spv::format_rgba16f]] RWTexture2D<float4> mirrorMade;
[[vk::binding( 25 )]] [[spv::format_rgba16f]] RWTexture2D<float4> softMade;
[[vk::binding( 30 )]] Texture2D<float> surfaceDepth;

[numthreads( 8, 8, 1 )]
void main( uint3 at : SV_DispatchThreadID )
{
	uint w, h;
	mirrorMade.GetDimensions( w, h );
	if ( at.x >= w || at.y >= h )
		return;
	float4 sum = 0.0, all_ = 0.0;
	float most = 0.0;
	const bool level = view_surface.y == 0.0;
	const float surface = level ? 0.0 : ( surfaceDepth.Load( int3( at.xy, 0 ) ) - view_depths.y ) / view_depths.x;
	for ( int i = 0; i < 4; i++ )
	{
		const int2 pixel = int2( at.xy ) * 2 + int2( i % 2, i / 2 );
		const float nearness = NearnessAt( pixel + int2( view_port.xy ), 0 );
		// a sky that's known nowhere else is mirrored from here too
		if ( nearness <= 0.0 && ( view_airVolume.y > 0.0 || view_quality.z > 0.0 ) )
			continue;
		const float4 color = float4( behind.Load( int3( min( pixel, int2( view_port.zw ) - 1 ), 0 ) ).rgb, 1.0 );
		if ( nearness <= 0.0 )
		{
			sum += color;
			continue;
		}
		all_ += color;
		const float2 way = WayAhead( float2( pixel ) + view_port.xy + 0.5 );
		const float3 place = ( view_across.xyz * way.x + view_up.xyz * way.y + view_ahead.xyz ) / nearness;
		// the water mirrors nothing under it
		if ( level ? dot( place, view_ground[2].xyz ) < view_surface.x : surface * view_depths.z > 1.0 && nearness < surface )
			continue;
		sum += color;
		most = max( most, nearness );
	}
	softMade[at.xy] = all_ * 0.25;
	mirrorMade[at.xy] = sum * 0.25;
	mirrorNearnessMade[at.xy] = most;
}

#else

float2 PixelOf( float3 v )
{
	const float2 flat_ = v.xy / ( v.z * float2( view_across.w, view_up.w ) ) - view_middle.xy;
	return ( flat_ * float2( 0.5, -0.5 ) + 0.5 ) * view_port.zw + view_port.xy;
}

float3 InView( float3 v )
{
	return float3( dot( view_across.xyz, v ), dot( view_up.xyz, v ), dot( view_ahead.xyz, v ) );
}

// What's drawn there so far, blurred over so many pixels
float3 BehindAt( float2 pixel, float blur )
{
	const float2 at = ( pixel - view_port.xy ) * view_middle.zw;
	const float level = log2( max( blur, 1.0 ) );
	float3 color = 0.0;
	if ( level < 1.0 )
		color = behind.SampleLevel( clamped, at, 0.0 ).rgb;
	if ( level > 0.0 )
	{
		const float4 blurred = soft.SampleLevel( clamped, at, level - 1.0 );
		color = lerp( color, blurred.rgb / max( blurred.a, 1e-3 ), min( level, 1.0 ) );
	}
	return color / view_light.x;
}

//-----------------------------------------------------------------------------
// The air: dx9.slang's GmxAirFilm, GmxAirAround, GmxAirTo and GmxAirMirrored
//-----------------------------------------------------------------------------
float3 AirFilm( float3 light )
{
	const float earthly = view_airSky[2].w;
	light = max( light, 0.0 );
	light = 0.33 * pow( lerp( light, dot( light, 1.0 / 3.0 ).xxx, 0.1 ) / 0.27, 1.45 );
	light = 0.78 * ( 1.0 - exp( -light / 0.78 ) );
	light = ( light - 0.08 * dot( light, 1.0 / 3.0 ) ) / 0.92;
	light = max( lerp( dot( light, float3( 0.2126, 0.7152, 0.0722 ) ).xxx, light, 1.22 ), 0.0 );
	const float over = light.g - 0.46 * light.r - 0.54 * light.b, wide = 0.08 * max( light.r, max( light.g, light.b ) );
	light.g = max( light.g - earthly * 0.5 * ( over + sqrt( over * over + wide * wide ) ), 0.0 );
	return light;
}

float3 AirAround( Texture2D from, float x, float y, float z )
{
	uint w, h;
	from.GetDimensions( w, h );
	const float dip = view_airSky[1].w, rows = float( h / 2 );
	const float up = max( asin( clamp( z, -1.0, 1.0 ) ) + dip, view_airSky[0].w < 0.0 ? 0.0 : -4.0 );
	const float s = sqrt( up >= 0.0 ? up / ( 1.57079633 + dip ) : -up / ( 1.57079633 - dip ) ) * ( rows - 1.0 );
	return AirFilm( from.SampleLevel( aroundOnce, float2( atan2( y, x ) / 6.28318531, ( up >= 0.0 ? rows - 0.5 - s : rows + 0.5 + s ) / ( rows * 2.0 ) ), 0.0 ).rgb );
}

bool HasAir()
{
	return view_airVolume.y > 0.0;
}

struct Air
{
	float3 light, left, gone;
	float share;
};

// What's in front of something at a pixel, that far ahead
Air AirTo( float2 pixel, float ahead )
{
	Air air;
	air.light = air.gone = 0.0;
	air.left = 1.0;
	air.share = 0.0;
	if ( !HasAir() )
		return air;
	const float2 ray = pixel * view_airPixel.xy + view_airPixel.zw;
	const float one = length( float3( ray, 1.0 ) ), away = one * ahead;
	float from = view_airVolume.x, over = view_airVolume.y;
	if ( view_airShell[1].w > 0.0 )
	{
		const float b = dot( view_airShell[0].xyz, float3( ray, 1.0 ) ) / one, down = max( -b, 0.0 ), outer = view_airShell[1].x, inner = view_airShell[1].y;
		from = 0.0;
		over = view_airShell[1].z;
		if ( outer <= 0.0 || ( b < 0.0 && b * b > outer ) )
		{
			from = outer > 0.0 ? outer / ( down + sqrt( b * b - outer ) ) : 0.0;
			over = max( ( b < 0.0 && b * b >= inner ? inner / ( down + sqrt( b * b - inner ) ) : outer > 0.0 ? down : b < 0.0 ? sqrt( max( inner, 0.0 ) ) : view_airShell[0].w ) - from, over );
		}
		over = 1.0 / over;
	}
	const float steps = view_airVolume.z, x = saturate( ( away - from ) * over );
	const float i = min( floor( sqrt( x ) * steps ), steps - 1.0 ), f = saturate( ( x * steps * steps - i * i ) / ( 2.0 * i + 1.0 ) );
	uint w, h, d;
	airLights.GetDimensions( w, h, d );
	const float3 size = float3( w, h, d ), at = ( float3( saturate( ray * view_airRay.xy + view_airRay.zw ) * ( size.xy - 1.0 ), i + f ) + 0.5 ) / size;
	air.light = airLights.SampleLevel( clamped, at, 0.0 ).rgb;
	air.left = airLefts.SampleLevel( clamped, at, 0.0 ).rgb;
	const float3 way = float3( ray, 1.0 ) * ahead;
	air.share = smoothstep( 0.7, 1.0, way.z * abs( view_airSky[0].w ) );
	if ( view_airVolume.w > 0.0 )
	{
		const float2 land = abs( float2( dot( view_airLand[0].xyz, way ) + view_airLand[0].w, dot( view_airLand[1].xyz, way ) + view_airLand[1].w ) );
		air.share = max( air.share, smoothstep( 1.0 - view_airVolume.w, 1.0, max( land.x, land.y ) ) );
	}
	if ( air.share > 0.0 )
	{
		const float3 on = normalize( way );
		air.gone = AirAround( airBehind, dot( view_airSky[0].xyz, on ), dot( view_airSky[1].xyz, on ), dot( view_airSky[2].xyz, on ) );
	}
	return air;
}

float3 Over( Air air, float3 color )
{
	return lerp( color * air.left + air.light, air.gone, air.share );
}

//-----------------------------------------------------------------------------
// The sun: gmx_sun.slang's
//-----------------------------------------------------------------------------
float CascadeAt( int cascade, float2 uv, float d )
{
	if ( cascade == 0 )
		return cascade0.SampleCmpLevelZero( compared, uv, d );
	if ( cascade == 1 )
		return cascade1.SampleCmpLevelZero( compared, uv, d );
	if ( cascade == 2 )
		return cascade2.SampleCmpLevelZero( compared, uv, d );
	return cascade3.SampleCmpLevelZero( compared, uv, d );
}

// How much of the sun gets to a place, from the frame's origin
float SunSeen( float3 position, float3 normal, float2 pixel )
{
	if ( sun.direction.w == 0.0 )
		return 1.0;
	float dark = 0.0, left = 1.0;
	const float angle = 6.2831853 * Grain( pixel );
	const float2 turn = float2( cos( angle ), sin( angle ) );
	for ( int c = 0; c < int( sun.quality.z ) && c < 4; c++ )
	{
		const float texel = sun.texel[c];
		const float4 p = float4( position + normal * texel * 1.5, 1.0 );
		const float3 at = float3( dot( sun.cascades[c * 3], p ), dot( sun.cascades[c * 3 + 1], p ), dot( sun.cascades[c * 3 + 2], p ) );
		const float2 inward = min( at.xy, 1.0 - at.xy );
		const float edge = min( inward.x, inward.y ) - 2.0 * sun.quality.x;
		if ( edge < 0.0 || at.z > 1.0 )
			continue;
		const float d = at.z - texel * length( sun.cascades[c * 3 + 2].xyz );
		float lit = 0.0;
		for ( int t = 0; t < 4; t++ )
		{
			const float2 tap = float2( t == 0 ? -0.6 : t == 1 ? 0.2 : t == 2 ? 0.6 : -0.2, t == 0 ? -0.2 : t == 1 ? -0.6 : t == 2 ? 0.2 : 0.6 );
			lit += CascadeAt( c, at.xy + float2( tap.x * turn.x - tap.y * turn.y, tap.x * turn.y + tap.y * turn.x ) * ( 1.5 * sun.quality.x ), d );
		}
		const float share = smoothstep( 0.0, sun.quality.w, edge );
		dark += left * share * ( 1.0 - lit * 0.25 );
		left *= 1.0 - share;
		if ( left <= 0.0 )
			break;
	}
	return 1.0 - dark;
}

float2 Day( float rise )
{
	return lerp( float2( 1.0, 1.0 ), float2( smoothstep( -0.02, 0.25, rise ), smoothstep( -0.15, 0.4, rise ) ), view_bend[3].zw );
}

// What lights something flat in it. A map without the sun drawn in the game has it as bright as its colour says
float3 LightOn( float seen )
{
	if ( sun.sky.w == 0.0 )
		return 1.0;
	const float rise = dot( view_ground[2].xyz, sun.direction.xyz );
	const float2 day = Day( rise );
	return min( sun.sky.rgb * day.y + sun.color.rgb * ( saturate( rise ) * day.x * seen ), 1.0 );
}

//-----------------------------------------------------------------------------
// Ripples
//-----------------------------------------------------------------------------
struct Ripples
{
	float2 slope;		// how it rises along the ground's two ways
	float lost;			// how far slopes too small to see here go to either side, squared
};

// What each size's slopes are multiplied by, and how far those of the game's own textures go to either side
static const float STEEP[4] = { 1.8, 1.9, 1.7, 1.3 };
static const float SPREAD = 0.03;

// How wide a patch is, of the texture
static const float PATCH = 0.7;

float Random( float2 cell )
{
	cell -= 256.0 * floor( cell / 256.0 );
	return frac( 52.9829189 * frac( dot( cell, float2( 0.06711056, 0.00583715 ) ) ) );
}

// A texture moved by another way in each patch of it: I. Quilez, Texture Repetition. One of the two is moved where only the other shows
float3 Unlike( Texture2D from, float2 at, float2 patch )
{
	const float2 cell = floor( patch ), f = smoothstep( 0.0, 1.0, patch - cell );
	const float noise = lerp( lerp( Random( cell ), Random( cell + float2( 1, 0 ) ), f.x ), lerp( Random( cell + float2( 0, 1 ) ), Random( cell + float2( 1, 1 ) ), f.x ), f.y ) * 8.0;
	const float even = 2.0 * floor( noise * 0.5 + 0.5 ), odd = 2.0 * floor( noise * 0.5 ) + 1.0;
	return lerp( from.Sample( wrapped, at + sin( float2( 3.0, 7.0 ) * even ) ).xyz, from.Sample( wrapped, at + sin( float2( 3.0, 7.0 ) * odd ) ).xyz, smoothstep( 0.2, 0.8, abs( noise - even ) ) );
}

// high_: how far the eye is over it
Ripples RipplesAt( float2 place, float away, float grazing, float high_ )
{
	Ripples r;
	r.slope = 0.0;
	// finer ones than any texture has
	r.lost = 0.0003 * water_ripples.x * water_ripples.x;
	// a pixel on the water, longer the flatter it's looked over
	const float wide = away * 2.0 * view_up.w / view_port.w / max( grazing, 0.01 );
	for ( int i = 0; i < 4; i++ )
	{
		const float4 w = water_ripple[i];
		const float2 at = float2( w.x * place.x - w.y * place.y, w.y * place.x + w.x * place.y );
		const float all = SPREAD * STEEP[i] * water_ripples.x;
		// the texture's slopes are between a 64th and a quarter of it long. Its own blurring takes those a pixel is wider than
		const float gone = saturate( ( log2( max( wide * length( w.xy ), 1e-6 ) ) + 5.5 ) / 4.0 );
		const float share = STEEP[i] * saturate( 3.0 - 3.0 * gone );
		r.lost += all * all * gone * ( 2.0 - gone );
		if ( share <= 0.0 )
			continue;
		// its repeating shows from a few times as high up as it's wide
		const float high = i < 2 ? 0.0 : smoothstep( 3.0, 6.0, high_ * length( w.xy ) );
		const bool more = i % 2 == 1 && water_has.y != 0;
		float3 n = 0.0;
		if ( high < 1.0 )
			n = more ? moreNormals.Sample( wrapped, at + w.zw ).xyz : normals.Sample( wrapped, at + w.zw ).xyz;
		if ( high > 0.0 )
		{
			const float2 its = at * PATCH + ( i == 2 ? water_patches.xy : water_patches.zw );
			n = lerp( n, more ? Unlike( moreNormals, at + w.zw, its ) : Unlike( normals, at + w.zw, its ), high );
		}
		n = n * 2.0 - 1.0;
		// turned back
		const float2 s = n.xy / max( n.z, 0.2 );
		r.slope += float2( w.x * s.x + w.y * s.y, -w.y * s.x + w.x * s.y ) / length( w.xy ) * share;
	}
	r.slope *= water_ripples.x;
	return r;
}

// What lies on flowing water goes along with it: waterplaces.h's patterns, each along a way and at a speed of its own. A place shows
// the three nearest to its flow, by how near they are
static const int WAYS = 24;
static const int PACES = 18;
static const float SLOWEST = 16.0;		// slower ones have less and less of it, and more of what still water has
static const float FASTER = 1.25;

struct Flowing
{
	int pattern[3];		// one that's near in two places is in the same one of the three there. Its texture's place goes on evenly
	float2 way[3];
	float share[3];
	float longer[3];	// how much it's drawn out along the flow
	float larger[3];
	float side[3];		// -1 for a mirrored one
	float steeper;		// for what's lost where some lie over each other
};

Flowing FlowingAt( float2 flow )
{
	Flowing f;
	float turn = atan2( flow.y, flow.x ) / ( 2.0 * PI ) * float( WAYS );
	turn += turn < 0.0 ? float( WAYS ) : 0.0;
	const float pace = clamp( log2( max( length( flow ), SLOWEST ) / SLOWEST ) / log2( FASTER ), 0.0, float( PACES - 1 ) );
	const int i = min( int( turn ), WAYS - 1 ), j = min( int( pace ), PACES - 2 );
	const float x = turn - float( i ), y = pace - float( j );
	float squares = 0.0;
	for ( int k = 0; k < 3; k++ )
	{
		const int its = j + ( k == 2 || ( k == 1 && x <= y ) ? 1 : 0 ), way = ( i + ( k == 2 || ( k == 1 && x > y ) ? 1 : 0 ) ) % WAYS, kind = ( i + j + k ) % 3;
		const float share = k == 0 ? 1.0 - max( x, y ) : k == 1 ? abs( x - y ) : min( x, y ), angle = float( way ) * 2.0 * PI / float( WAYS );
		f.pattern[kind] = way * PACES + its;
		f.way[kind] = float2( cos( angle ), sin( angle ) );
		f.share[kind] = share;
		f.longer[kind] = 1.25 + 0.125 * float( its );
		f.larger[kind] = kind == 2 ? 1.13 : 1.0;
		f.side[kind] = kind == 1 ? -1.0 : 1.0;
		squares += share * share;
	}
	f.steeper = 1.0 / sqrt( squares );
	return f;
}

// Where one of them is in its texture. which: a size of ripples, or 3 for the foam. small: 1 / how wide that is
float2 InFlow( Flowing f, int kind, int which, float2 place, float small_, float longer )
{
	const uint from = water_flows[f.pattern[kind]][which];
	const float2 way = f.way[kind], at = float2( dot( place, way ) / longer, f.side[kind] * ( way.x * place.y - way.y * place.x ) );
	return at * ( small_ / f.larger[kind] ) + float2( float( from & 0xffffu ), float( from >> 16 ) ) / 65536.0;
}

// The same as RipplesAt for water that flows, without the swell
Ripples RipplesAlong( Flowing f, float2 place, float away, float grazing, float steep )
{
	Ripples r;
	r.slope = 0.0;
	r.lost = 0.0003 * water_ripples.x * water_ripples.x;
	const float wide = away * 2.0 * view_up.w / view_port.w / max( grazing, 0.01 );
	for ( int i = 0; i < 3; i++ )
	{
		const float small_ = length( water_ripple[i].xy ), all = SPREAD * STEEP[i] * water_ripples.x * steep;
		const float gone = saturate( ( log2( max( wide * small_, 1e-6 ) ) + 5.5 ) / 4.0 ), share = STEEP[i] * saturate( 3.0 - 3.0 * gone );
		r.lost += all * all * gone * ( 2.0 - gone );
		if ( share <= 0.0 )
			continue;
		const bool more = i == 1 && water_has.y != 0;
		for ( int k = 0; k < 3; k++ )
		{
			const float2 at = InFlow( f, k, i, place, small_, f.longer[k] );
			const float3 n = ( more ? moreNormals.Sample( wrapped, at ).xyz : normals.Sample( wrapped, at ).xyz ) * 2.0 - 1.0;
			// less steep the way it's drawn out, and as steep in all
			const float2 s = n.xy / max( n.z, 0.2 ) * float2( 1.0 / f.longer[k], f.side[k] ) * sqrt( 2.0 / ( 1.0 + 1.0 / ( f.longer[k] * f.longer[k] ) ) );
			r.slope += ( f.way[k] * s.x + float2( -f.way[k].y, f.way[k].x ) * s.y ) * ( share * f.share[k] );
		}
	}
	r.slope *= water_ripples.x * f.steeper * steep;
	return r;
}

//-----------------------------------------------------------------------------
// Foam
//-----------------------------------------------------------------------------
float FoamOver( float deep, float slow, float threads )
{
	const float near = saturate( 1.0 - deep / water_foam.x );
	// lines of it come in one after another, not everywhere at once. Sharp to the shore, and breaking up behind
	const float wash = frac( view_light.w * 0.08 - near * 1.1 + slow * 1.3 ), line_ = smoothstep( 0.0, 0.04, wash ) * pow( 1.0 - wash, 2.5 );
	const float much = saturate( near * ( 0.18 + 0.75 * line_ ) + 0.25 * smoothstep( 0.85, 1.0, near ) ) * water_foamColor.w;
	return 0.9 * smoothstep( 1.0 - much, 1.5 - much, threads ) * smoothstep( 0.0, 0.1, much );
}

static float its_change;	// how much the depth changes over the pixel
static float its_mixed;		// how much its foam goes by all of that and not by one place, 0 to 1
static float its_wet;		// how many of its samples are under water

// How much of a place it covers, where the water's that deep
float FoamAt( float2 place, float deep )
{
	const float reach = water_foam.x;
	// deep is where the pixel's shallowest sample is
	const float count = max( view_depths.w, 1.0 ), apart = its_change / count, least = max( deep - apart, 0.0 );
	if ( water_foamColor.w <= 0.0 || ( its_mixed > 0.0 ? least : deep ) >= reach || water_has.z == 0 )
		return 0.0;
	const float slow = foams.Sample( wrapped, place * water_foamAt[1].x + water_foamAt[1].yz ).g;
	const float threads = max( foams.Sample( wrapped, place * water_foamAt[0].x + water_foamAt[0].yz ).r, 0.85 * foams.Sample( wrapped, place.yx * water_foamAt[2].x + water_foamAt[2].yz ).r );
	const float there = deep < reach ? FoamOver( deep, slow, threads ) : 0.0;
	if ( its_mixed <= 0.0 )
		return there;
	// each sample has what's between it and the one before, the first one all from the shore on
	const float end = min( deep + apart * ( its_wet - 1.0 ), reach );
	float sum = 0.0;
	for ( int i = 0; i < 8; i++ )
	{
		// more of them near the shore, where most of it is
		const float t = ( float( i ) + 0.5 ) / 8.0, at = lerp( least, end, t * t );
		// going by the shallowest of its samples makes a pixel at the shore as white as that one is
		const float more = lerp( ( count + 1.0 ) * 0.5, 1.0, smoothstep( 0.6, 1.4, at / apart ) );
		// as much as Usual shows of it there
		const float foam = FoamOver( at, slow, threads );
		sum += foam * max( smoothstep( 0.0, max( water_clear.w, 1e-3 ), at ), foam * smoothstep( 0.0, 0.5, at ) ) * more * t * 2.0;
	}
	return lerp( there, min( sum / 8.0 * ( end - least ) / max( apart * its_wet, 1e-3 ), 0.9 ), its_mixed );
}

// On water that flows: lines of it, broken up, in loose groups that go along, with clear water between them. swift: how much of
// that there is, up to 1
float FoamAlong( Flowing f, float2 place, float deep, float rough, float swift )
{
	const float near = saturate( 1.0 - deep / water_foam.x );
	if ( water_foamColor.w <= 0.0 || ( near <= 0.0 && rough + swift <= 0.0 ) || water_has.z == 0 )
		return 0.0;
	// large ones and where the groups are, then small ones six times in each of those
	float4 seen = 0.0;
	for ( int k = 0; k < 3; k++ )
	{
		const float2 at = InFlow( f, k, 3, place, water_foamAt[0].x / 6.0, 4.0 );
		seen += f.share[k] * float4( foams.Sample( wrapped, at ).rg, foams.Sample( wrapped, at * 6.0 ).rg );
	}
	// as far apart as in one of them
	const float4 mean = float4( 0.35, 0.5, 0.35, 0.5 );
	seen = mean + ( seen - mean ) * f.steeper;
	const float group = smoothstep( 0.0, 0.35, seen.y - lerp( 0.55, 0.3, swift ) ), broken = smoothstep( 0.38, 0.62, seen.w );
	const float lines = max( smoothstep( 0.32, 0.85, seen.z - 0.3 * seen.w ) * broken, 0.4 * smoothstep( 0.15, 0.75, seen.x - 0.3 * seen.y ) * saturate( 0.3 + seen.z ) );
	const float much = saturate( near * 0.18 + rough * ( 0.35 + 0.65 * seen.y ) ) * water_foamColor.w;
	return max( 0.9 * smoothstep( 1.0 - much, 1.5 - much, seen.z ) * smoothstep( 0.0, 0.1, much ), smoothstep( 0.0, 0.2, swift ) * lerp( 0.36, 0.75, swift ) * water_foamColor.w * group * lines );
}

//-----------------------------------------------------------------------------
// What it mirrors
//-----------------------------------------------------------------------------
float3 SkyAt( float3 way )
{
	const float up = max( dot( way, view_ground[2].xyz ), 0.003 );
	if ( HasAir() )
		return AirAround( airAround, dot( view_airWorld[0].xyz, way ), dot( view_airWorld[1].xyz, way ), max( dot( view_airWorld[2].xyz, way ), 0.003 ) );
	if ( view_quality.z == 1.0 )
		return skyCube.SampleLevel( clamped, way, 0.0 ).rgb * view_quality.w;
	if ( view_quality.z == 0.0 )
		return lerp( float3( 0.45, 0.58, 0.72 ), float3( 0.16, 0.3, 0.55 ), up );
	const float toSun = dot( view_paint[3].xyz, view_paint[3].xyz ) > 1e-6 ? max( dot( normalize( view_paint[3].xyz ), way ), 0.0 ) : 0.0;
	const float dusk = ( ( 1.0 - up ) * 8.0 + toSun ) / 9.0, share = pow( max( dusk, 0.0 ), 10.0 - 5.0 * view_paint[2].w ) * view_paint[3].w;
	const float3 color = lerp( view_paint[1].rgb, view_paint[0].rgb, pow( up, view_paint[0].w ) );
	return max( color * ( 1.0 - 0.5 * share ) + view_paint[2].rgb * share, 0.0 ) * view_paint[1].w;
}

// How far along the way from start to stop, both pixels, the screen has something. Nearness goes evenly from one to the other's.
// Under 0 for nothing. Squares that have nothing near enough are gone past whole: Y. Uludag, Hi-Z Screen-Space Cone-Traced Reflections, 2014
float Along( float2 start, float2 stop, float nearStart, float nearStop, float most )
{
	const float2 from = ( start - view_port.xy ) * 0.5, go = ( stop - start ) * 0.5, way = abs( go ) < 1e-4 ? 1e-4 : go;
	const float texel = 1.0 / max( max( abs( go.x ), abs( go.y ) ), 1e-3 );
	float s = 1.5 * texel;
	int level = 1;
	for ( int i = 0; i < int( view_quality.x ) && s < most; i++ )
	{
		const float size = exp2( float( level ) );
		const float2 cell = floor( ( from + go * s ) / size ), edge = ( ( cell + ( way > 0.0 ? 1.0 : 0.0 ) ) * size - from ) / way;
		const float next = max( min( edge.x, edge.y ), s ) + 0.02 * texel;
		const float seen = mirrorNearness.Load( int3( cell, level ) ), in_ = lerp( nearStart, nearStop, s ), out_ = lerp( nearStart, nearStop, min( next, most ) );
		if ( seen > min( in_, out_ ) )
		{
			if ( level > 0 )
			{
				level--;
				continue;
			}
			// what's nearer than the water there is in front of it all, and it can go on behind something
			if ( seen < nearStart * 1.02 && max( in_, out_ ) > seen * 0.9 )
				return min( s, most );
		}
		else
			level = min( level + 1, 5 );
		s = next;
	}
	return -1.0;
}

// What's on the screen that way from a place in the view, times how much of it there is, w that much
float4 ScreenAt( float3 from, float3 way, float rough )
{
	// up to where it goes past the horizon, or most of the way back to the eye
	const float3 end = way.z > 0.02 ? way : from + way * ( 0.85 * from.z / max( -way.z, 0.02 ) );
	const float2 start = PixelOf( from ), stop = PixelOf( end );
	// how much further apart than their pixels neighbours look
	const float apart = max( length( ddx( stop ) ), length( ddy( stop ) ) );
	const float nearStart = 1.0 / from.z, nearStop = way.z > 0.02 ? 0.0 : 1.0 / max( end.z, 1e-3 );
	const float2 go = stop - start, low = view_port.xy, high = view_port.xy + view_port.zw;
	const float2 edges = float2( go.x > 0.0 ? high.x - start.x : low.x - start.x, go.y > 0.0 ? high.y - start.y : low.y - start.y ) / ( abs( go ) < 1e-3 ? 1e-3 : go );
	const float most = saturate( min( edges.x, edges.y ) );
	const float hit = Along( start, stop, nearStart, nearStop, most );
	// into a sky that's only on the screen
	const bool sky = hit < 0.0 && !HasAir() && view_quality.z == 0.0 && most >= 1.0 && nearStop == 0.0;
	if ( hit < 0.0 && !sky )
		return 0.0;
	const float s = sky ? 1.0 : hit, ray = 1.0 / max( lerp( nearStart, nearStop, s ), 1e-7 );
	const float2 at = start + go * s;
	float close = 1.0;
	if ( hit > 0.0 )
	{
		// something thin has the way go on behind it
		const float there = 1.0 / max( mirrorNearness.Load( int3( ( at - low ) * 0.5, 0 ) ), 1e-7 );
		close = saturate( 2.0 - ( ray - there ) / ( 0.04 * ray + 8.0 ) );
	}
	// the further from the water, the more blurred by slopes that aren't seen
	const float far = ( ray - from.z ) / ray, blur = max( sqrt( rough * rough + 0.001 * water_ripples.x * water_ripples.x ) * far / view_up.w * view_port.w, apart * s );
	const float2 inward = min( at - low, high - at ) / view_port.zw;
	const float4 its = mirror.SampleLevel( clamped, ( at - low ) * view_middle.zw, log2( max( blur * 0.5, 1.0 ) ) );
	// softly out at the edge of what's there
	return its * ( smoothstep( 0.0, 0.6, its.w ) * close * saturate( inward.x * 12.0 ) * saturate( inward.y * 12.0 ) / float4( view_light.xxx, 1.0 ) );
}

// How many of the slopes too small to see send it lower than u spreads over the middle: C. Cox and W. Munk's, seen from the side
float2 Lower( float2 u, float spread, float grazing )
{
	return 2.507 * grazing * sign( u ) * sqrt( 1.0 - exp( -0.6366 * u * u ) ) - spread * exp( -0.5 * u * u );
}

// ScreenAt for slopes too small to see that send it far up and down. What they mirror is all on one line up the screen, and each
// piece of it counts by how many slopes there are for it. grazing: the sine of the angle it's looked at
float4 ScreenOver( float3 from, float3 way, float3 up, float rough, float grazing )
{
	const float spread = 2.0 * rough, middle = dot( way, up ), highest = min( middle + 2.5 * spread, 0.95 );
	const float3 top = normalize( way - up * middle ) * sqrt( 1.0 - highest * highest ) + up * highest;
	if ( top.z < 0.1 )
		return 0.0;
	const float3 first = from / from.z, along = top / top.z - first;
	const float2 height = float2( dot( first, up ), dot( along, up ) );
	const float3 square = float3( dot( first, first ), 2.0 * dot( first, along ), dot( along, along ) );
	const float2 start = PixelOf( from ), go = PixelOf( top ) - start, low = view_port.xy, high = view_port.xy + view_port.zw;
	const float2 edges = float2( go.x > 0.0 ? high.x - start.x : low.x - start.x, go.y > 0.0 ? high.y - start.y : low.y - start.y ) / ( abs( go ) < 1e-3 ? 1e-3 : go );
	const float most = saturate( min( edges.x, edges.y ) ), wide = length( go ), nearStart = 1.0 / from.z;
	// most of an open sea has nothing on all of it
	float some = 0.0;
	for ( int k = 0; k < 3; k++ )
		some += mirror.SampleLevel( clamped, ( start + go * ( most * ( float( k ) * 2.0 + 1.0 ) / 6.0 ) - low ) * view_middle.zw, 6.0 ).w;
	if ( some <= 0.0 )
		return 0.0;
	const float2 all_ = Lower( float2( -middle / spread, 8.0 ), spread, grazing );
	float before = all_.x, s = 0.0;
	float4 sum = 0.0;
	// wider ones further up
	const float piece = view_port.w / ( 70.0 * wide );
	for ( int i = 1; i <= 13 && s < most; i++ )
	{
		const float end = min( piece * float( i ) * sqrt( float( i ) ), most ), half_ = 0.5 * ( s + end );
		const float2 at = start + go * half_;
		const float seen = mirrorNearness.Load( int3( ( at - low ) * 0.5, 0 ) );
		// how high its two ends are, in spreads from the middle. The lower one a bit nearer: what's under something that hangs isn't known
		const float2 left = 1.0 - seen * float2( 0.9, 1.0 ) / nearStart, ends = float2( s, end );
		const float2 u = ( ( left * height.x + ends * height.y ) / sqrt( left * left * square.x + left * ends * square.y + ends * ends * square.z ) - middle ) / spread;
		// nothing from under where it starts
		const float blur = min( wide * ( end - s ), wide * half_ / 1.5 );
		s = end;
		// too few slopes, or something nearer than the water is in front of it
		if ( u.y < -2.6 || seen >= nearStart )
			continue;
		const float4 its = mirror.SampleLevel( clamped, ( at - low ) * view_middle.zw, log2( max( blur * 0.5, 1.0 ) ) );
		if ( its.w <= 0.002 )
			continue;
		const float2 lower = Lower( u, spread, grazing ), inward = min( at - low, high - at ) / view_port.zw;
		const float under = max( lower.x, before ), now = max( lower.y, under );
		sum += its * ( ( now - under ) * saturate( inward.x * 24.0 ) * saturate( inward.y * 12.0 ) );
		before = now;
	}
	return sum / ( all_.y - all_.x ) / float4( view_light.xxx, 1.0 );
}

//-----------------------------------------------------------------------------
// What an artist's look can ask
//-----------------------------------------------------------------------------
// The pixel's own, for what doesn't take a place
static float3 its_place;
static float its_ahead;
static float its_first;		// InMiddle of its first sample
static float its_down;		// how far down it is to something that's one further than the water that way
static Air its_air;

// How deep something is under the water's surface at the pixel, when it's seen through another one
float DepthAt( float2 pixel, float nearness )
{
	return max( ( 1.0 / max( nearness, 1e-7 ) / its_ahead - 1.0 ) * length( its_place ) * its_down, 0.0 );
}

// Where what's under it is seen, with that normal
float2 Bent( Water w, float3 normal )
{
	const float pixels = 0.5 * view_port.w / view_up.w / its_ahead;
	const float2 bend = InView( normal - w.surface ).xy * float2( 1.0, -1.0 ) * ( pixels * water_ripples.w * min( w.depth, 96.0 ) * 0.25 );
	// not something in front of the water
	return NearnessAt( int2( w.pixel + bend ), 0 ) * its_first * its_ahead < 1.0 && dot( bend, bend ) > 0.25 ? w.pixel + bend : w.pixel;
}

float DepthBehind( Water w, float3 normal )
{
	const float2 at = Bent( w, normal );
	return all( at == w.pixel ) ? w.depth : DepthAt( at, NearnessAt( int2( at ), 0 ) * its_first );
}

float3 Behind( Water w, float3 normal )
{
	return BehindAt( Bent( w, normal ), DepthBehind( w, normal ) * SOFTENS * 0.5 * view_port.w / view_up.w / its_ahead );
}

float Fresnel( Water w, float3 normal )
{
	// slopes too small to see make it less even at a flat angle: E. Bruneton, 2010
	return 0.02 + 0.98 * pow( 1.0 - saturate( dot( w.toEye, normal ) ), 5.0 * exp( -2.69 * w.rough ) ) / ( 1.0 + 2.0 * pow( w.rough, 1.5 ) );
}

float3 Sky( float3 way )
{
	return SkyAt( normalize( way ) );
}

float3 Hazed( Water w, float3 color )
{
	return Over( its_air, color );
}

float3 Mirrored( Water w, float3 normal )
{
	// the engine's is hazed, and has the sky in it
	if ( water_has.w != 0 )
	{
		const float2 at = w.screen + InView( normal - w.surface ).xy * 0.5 / float2( view_across.w, view_up.w ) * float2( 1.0, -1.0 );
		return mirrorView.SampleLevel( clamped, float2( at.x, 1.0 - at.y ), 0.0 ).rgb * view_quality.y / view_light.x;
	}
	float3 way = reflect( -w.toEye, normalize( normal ) );
	way = normalize( way + w.up * max( 0.005 - dot( way, w.up ), 0.0 ) );
	// from steeply over it too little is mirrored for more than the sky to show
	const float steep = dot( w.toEye, w.up ), shows = view_quality.x > 0.0 ? saturate( 5.0 - 7.0 * steep ) : 0.0;
	// how far the screen's upper edge is over it, in spreads of the slopes that aren't seen
	const float over = ( dot( view_ahead.xyz + view_up.xyz * view_up.w, w.up ) / sqrt( 1.0 + view_up.w * view_up.w ) - dot( way, w.up ) ) / ( 2.0 * max( w.rough, 1e-3 ) );
	const float unseen = smoothstep( 0.015, 0.019, w.rough ) * saturate( 10.0 - 27.0 * steep ) * smoothstep( -2.5, -1.2, over );
	float4 screen = 0.0;
	if ( shows > 0.0 )
	{
		const float3 from = InView( its_place ), to = InView( normalize( way + w.up * max( 0.02 - dot( way, w.up ), 0.0 ) ) );
		if ( unseen < 1.0 )
			screen = ScreenAt( from, to, w.rough ) * ( 1.0 - unseen );
		if ( unseen > 0.0 )
			screen += ScreenOver( from, to, InView( w.up ), w.rough, saturate( dot( w.toEye, normalize( normal ) ) ) ) * unseen;
		screen *= shows;
	}
	// slopes that aren't seen here have it from a bit higher and lower too
	const float3 sky = Over( its_air, 0.5 * ( SkyAt( normalize( way + w.up * w.rough * 0.2 ) ) + SkyAt( normalize( way - w.up * min( w.rough, dot( way, w.up ) * 0.8 ) ) ) ) );
	return sky * ( 1.0 - screen.w ) + screen.rgb;
}

float2 Tile( Water w, float wide )
{
	// what's lost in dividing, or it would be a little off a long way from the origin, by another little in each square
	const float squares = SQUARE / wide, lost = mad( -squares, wide, SQUARE ) / wide;
	const float2 ground = float2( dot( its_place, view_ground[0].xyz ), dot( its_place, view_ground[1].xyz ) );
	return frac( water_places.xy * frac( squares ) ) + water_places.xy * lost + ( water_places.zw + ground ) / wide;
}

// The sun in the ripples, seen and not: C. Cox and W. Munk
float3 Glint( Water w )
{
	const float steepness = 0.0006 + w.rough * w.rough * 2.0;
	const float3 half_ = normalize( w.toEye + w.sun );
	const float upward = max( dot( half_, w.normal ), 0.05 );
	const float share = exp( ( 1.0 - 1.0 / ( upward * upward ) ) / steepness ) / ( 4.0 * PI * steepness * max( dot( w.toEye, w.up ), 0.12 ) );
	const float3 bright = w.sunlight * ( share * w.glint * ( 0.02 + 0.98 * pow( 1.0 - saturate( dot( half_, w.toEye ) ), 5.0 ) ) );
	return its_air.left * bright / ( 1.0 + bright );
}

float4 Usual( Water w )
{
	// light goes down and comes back up on a way that's bent by the surface, the steeper one of the two
	const float grazing = saturate( dot( w.toEye, w.surface ) ), steep = sqrt( 1.0 - ( 1.0 - grazing * grazing ) / 1.777 );
	const float2 at = Bent( w, w.normal );
	const float deep = all( at == w.pixel ) ? w.depth : DepthAt( at, NearnessAt( int2( at ), 0 ) * its_first );
	const float3 through = exp( -deep * ( 1.0 / steep + 0.6 ) / max( w.clear, 1e-3 ) );
	// some of the light from under it goes a long way to the side first, more the deeper that is
	const float pixels = deep * 0.5 * view_port.w / view_up.w / its_ahead, astray = 0.6 * ( 1.0 - exp( -2.0 * deep / max( w.clear.g, 1e-3 ) ) );
	float3 color = lerp( BehindAt( at, pixels * SOFTENS ), BehindAt( at, pixels ), astray ) * through + Over( its_air, w.color * lerp( LightOn( 1.0 ), w.light, 0.5 ) ) * ( 1.0 - through );
	if ( w.reflection > 0.0 )
		color = lerp( color, Mirrored( w, w.normal ) * w.tint, saturate( Fresnel( w, w.normal ) * w.reflection ) );
	if ( w.glint > 0.0 )
		color += Glint( w ) * max( 1.0 - color, 0.0 );
	// foam on a part of the pixel covers that and leaves the rest as it is
	const float covers = lerp( max( w.edge, w.foam * smoothstep( 0.0, 0.5, w.depth ) ), w.foam + ( 1.0 - w.foam ) * w.edge, its_mixed );
	color = lerp( color, Over( its_air, w.foamColor * w.light ), lerp( w.foam, w.foam / max( covers, 1e-3 ), its_mixed ) );
	return float4( color, covers );
}

//-----------------------------------------------------------------------------
// All of it
//-----------------------------------------------------------------------------
// Water that falls, from the side: white, in threads that come down with it. fallen: across it, and for how many seconds it has
float4 Falling( Water w, float2 fallen )
{
	const float2 at = float2( fallen.x / 160.0, fallen.y - w.time );
	const float threads = water_has.z == 0 ? 0.7 : max( foams.Sample( wrapped, at ).r, foams.Sample( wrapped, at * float2( 2.3, 1.0 ) + float2( 0.3, 0.7 ) ).r );
	return float4( Over( its_air, w.foamColor * w.light ), 0.55 + 0.45 * threads );
}

float4 main( float4 at : SV_Position, float3 place : TEXCOORD0, float4 flow : TEXCOORD1, float3 slope : TEXCOORD2 ) : SV_Target
{
	// the higher of two waters is the one that's seen
	if ( slope.z > 0.5 )
		discard;
	its_place = place;
	its_ahead = 1.0 / at.w;
	its_air = AirTo( at.xy, its_ahead );
	c0 = water_numbers[0];
	c1 = water_numbers[1];
	c2 = water_numbers[2];
	c3 = water_numbers[3];

	Water w;
	w.away = length( place );
	w.toEye = -place / w.away;
	w.up = view_ground[2].xyz;
	w.surface = normalize( w.up - view_ground[0].xyz * slope.x - view_ground[1].xyz * slope.y );
	const bool falls = flows && flow.z < -0.5;
	w.flow = falls ? 0.0 : view_ground[0].xyz * flow.x + view_ground[1].xyz * flow.y + w.up * dot( flow.xy, slope.xy );
	w.time = view_light.w;
	w.pixel = at.xy;
	w.screen = ( at.xy - view_port.xy ) / view_port.zw;
	const float grazing = saturate( dot( w.toEye, w.surface ) );
	its_down = grazing / max( dot( w.surface, w.up ), 0.05 );

	// of a pixel with something in front of the water too, what's behind it
	its_first = 1.0;
#ifdef SAMPLES
	its_first = InMiddle( at.w, 0 );
#endif
	float nearness = NearnessAt( int2( at.xy ), 0 ) * its_first;
	its_wet = 1.0;
#ifdef SAMPLES
	its_wet = nearness * its_ahead <= 1.0 ? 1.0 : 0.0;
	for ( int k = 1; k < int( view_depths.w ); k++ )
	{
		const float other = NearnessAt( int2( at.xy ), k ) * InMiddle( at.w, k );
		its_wet += other * its_ahead <= 1.0 ? 1.0 : 0.0;
		nearness = nearness * its_ahead > 1.0 || ( other * its_ahead <= 1.0 && other > nearness ) ? other : nearness;
	}
	its_wet = max( its_wet, 1.0 );
#endif
	w.depth = DepthAt( at.xy, nearness );
	w.edge = smoothstep( 0.0, max( water_clear.w, 1e-3 ), w.depth );

	// what falls more than one for one along isn't the bottom but the edge of something in front of it
	const float bottom = ( 1.0 / max( NearnessAt( int2( at.xy ), 0 ) * its_first, 1e-7 ) / its_ahead - 1.0 ) * w.away * its_down;
	const float change = length( float2( ddx( bottom ), ddy( bottom ) ) );
	its_change = max( min( change, w.away * 4.0 * view_up.w / view_port.w / max( grazing, 0.01 ) - change ), 0.0 );
	// the last tenth of the depth foam reaches has the most of it
	its_mixed = saturate( ( its_change / max( water_foam.x, 1e-3 ) - 0.02 ) / 0.04 );

	const float2 ground = float2( dot( place, view_ground[0].xyz ), dot( place, view_ground[1].xyz ) );
	const float over = -dot( place, w.up );
	Ripples ripples;
	if ( !flows || falls || dot( flow.xy, flow.xy ) < 1.0 )
	{
		ripples = RipplesAt( ground, w.away, grazing, over );
		w.foam = falls ? 0.0 : FoamAt( ground, w.depth );
	}
	else
	{
		const float fast = length( flow.xy ), falling = length( slope.xy ), still = 1.0 - smoothstep( 0.0, SLOWEST, fast );
		const Flowing f = FlowingAt( flow.xy );
		ripples = RipplesAlong( f, ground, w.away, grazing, lerp( 0.45, 1.25, smoothstep( 40.0, 320.0, fast ) ) + saturate( falling * 2.0 - 0.1 ) );
		w.foam = FoamAlong( f, ground, w.depth, saturate( fast * 0.002 - 0.5 ) + saturate( falling * 2.5 - 0.3 ), saturate( smoothstep( 120.0, 520.0, fast ) + falling * 1.5 ) );
		if ( still > 0.0 )
		{
			const Ripples other = RipplesAt( ground, w.away, grazing, over );
			// as steep where they're mixed as where they aren't
			ripples.slope = lerp( ripples.slope, other.slope, still ) / sqrt( 1.0 - 2.0 * still * ( 1.0 - still ) );
			ripples.lost = lerp( ripples.lost, other.lost, still );
			w.foam = lerp( w.foam, FoamAt( ground, w.depth ), still );
		}
		its_mixed *= still;
	}
	w.normal = normalize( w.surface - view_ground[0].xyz * ripples.slope.x - view_ground[1].xyz * ripples.slope.y );
	w.rough = sqrt( max( ripples.lost, 1e-8 ) );

	const float seen = SunSeen( place + float3( view_ground[0].w, view_ground[1].w, view_ground[2].w ), w.up, at.xy );
	w.sun = sun.direction.xyz;
	w.sunlight = sun.sky.w == 0.0 ? 0.0 : sun.color.rgb * ( seen * Day( dot( w.up, w.sun ) ).x );
	w.light = LightOn( seen );
	w.color = water_color.rgb;
	w.clear = water_clear.rgb;
	w.tint = water_tint.rgb;
	w.foamColor = water_foamColor.rgb;
	w.reflection = water_color.w;
	w.glint = water_tint.w;

#ifdef ARTIST
	const float4 look = falls ? Falling( w, flow.xy ) : Look( w );
#else
	const float4 look = falls ? Falling( w, flow.xy ) : Usual( w );
#endif
	float3 color = lerp( BehindAt( at.xy, 0.0 ), look.rgb, saturate( look.a ) ) * view_light.x;
	color += ( Grain( at.xy ) - 0.5 ) * view_light.z * max( 2.2 * pow( max( color, 0.0 ), 0.545 ), 0.0774 );
	// what isn't a number would stay in the picture
	return float4( color.r >= 0.0 || color.r < 0.0 ? max( color, 0.0 ) : 0.0, falls ? 1.0 : flow.w );
}

#endif

#endif
