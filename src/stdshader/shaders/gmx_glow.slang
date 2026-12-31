// How a wall's material glows (gmx/world/glow.h), which gmx_shaderapi gives the draw (gmx_shaderapi.h's GmxGlowConstants)

#ifndef GMX_GLOW_SLANG
#define GMX_GLOW_SLANG

#include "gmx_glow_shared.slang"

// vkdxso.h's: 0 not at all, 1 by a mask, 2 as a box far off
[vk::constant_id( 101 )] const int GMX_GLOW = 0;

// the ground's place, no draw is both
[[vk::binding( 28, 0 )]] cbuffer GmxGlow
{
	float4 gmx_glowColour;			// rgb what the mask is multiplied by, w how many of the windows are lit
	float4 gmx_glowWindows;			// xy how many the mask has across and down, z 1 where the vertices' alpha is a wall's number,
									// w how much of its light the wall itself gets
	float4 gmx_glowSquares;			// xy how many squares the table has across and down, 0 where windows are read from the mask
	// a mask's: which window each of its squares is of, a byte each. For boxes: rgb what the materials they can be of glow like in all,
	// w how much of that the wall itself gets
	uint4 gmx_glowTable[64];
};
DX9_SAMPLER( 10 ) Sampler2D gmx_glowMask;

// Of a window's mean light: what the wall round it gets, how much of that is close to the window, and what's everywhere
#define GMX_GLOW_ROUND 0.5
#define GMX_GLOW_CLOSE 0.35
#define GMX_GLOW_ACROSS 0.12
// All windows lit, over the wall
#define GMX_GLOW_ROUND_MEAN ( GMX_GLOW_ROUND * lerp( 1.0, 1.138, GMX_GLOW_CLOSE ) )

bool GmxGlowNumbered()
{
	return GMX_GLOW == 1 && gmx_glowWindows.z > 0.5;
}

// Whether the vertices' alpha says how it glows, not how much shows through it
bool GmxGlowOwnsAlpha()
{
	return GMX_GLOW == 2 || GmxGlowNumbered();
}

// 1 where the window there is lit
float GmxGlowLit( float2 uv, uint wall )
{
	float2 size = gmx_glowSquares.xy;
	if ( size.x == 0.0 )
	{
		uint width, height;
		gmx_glowMask.GetDimensions( width, height );
		size = float2( width, height );
	}
	float2 texel = floor( uv * size ), repeat = floor( texel / size );
	texel -= repeat * size;
	uint window;
	if ( gmx_glowSquares.x == 0.0 )
		window = uint( gmx_glowMask.SampleLevel( ( texel + 0.5 ) / size, 0.0 ).a * 255.0 + 0.5 );
	else
	{
		uint square = uint( texel.y * size.x + texel.x );
		window = gmx_glowTable[square >> 4][square >> 2 & 3u] >> ( ( square & 3u ) * 8u ) & 255u;
	}
	return GmxGlowNumber( int( repeat.x ), int( repeat.y ), window, wall ) < gmx_glowColour.w ? 1.0 : 0.0;
}

// Where windows are too small to tell apart a wall has brighter and darker parts, about this many of its windows wide. 1 on average
float GmxGlowParts( float2 windows, float wide, uint wall )
{
	float2 at = windows / wide - 0.5, corner = floor( at ), between = smoothstep( 0.0, 1.0, at - corner );
	float4 part;
	for ( int k = 0; k < 4; k++ )
		part[k] = GmxGlowNumber( int( corner.x ) + ( k & 1 ), int( corner.y ) + ( k >> 1 ), uint( wide ), wall );
	// few that are bright
	part *= part * 3.0;
	return lerp( lerp( part.x, part.y, between.x ), lerp( part.z, part.w, between.x ), between.y );
}

// What a box far off glows like. itself: 1 for what of that its own walls get, 0 for all of it
float3 GmxGlowFar( float2 uv, float alpha, float3 toEye, float itself )
{
	int2 glow = clamp( int2( uv ), 0, 63 );
	float4 one = asfloat( gmx_glowTable[glow.x] ), two = asfloat( gmx_glowTable[glow.y] );
	// how much brighter it is from above, in eighths of a doubling. Near the ground houses hide each other
	float above = exp2( alpha * 255.0 / 8.0 * saturate( 5.0 * toEye.z / length( toEye ) ) );
	return ( one.rgb * ( GmxGlowFarShare( uv.x ) * lerp( 1.0, one.w, itself ) ) + two.rgb * ( GmxGlowFarShare( uv.y ) * lerp( 1.0, two.w, itself ) ) ) * above;
}

float3 GmxGlowAt( float2 uv, float alpha, float3 toEye )
{
	if ( GMX_GLOW == 2 )
		return GmxGlowFar( uv, alpha, toEye, 0.0 );
	if ( gmx_glowColour.w <= 0.0 )
		return float3( 0.0, 0.0, 0.0 );
	uint wall = GmxGlowNumbered() ? uint( alpha * 255.0 + 0.5 ) : 255u;
	float2 right = ddx( uv ), down = ddy( uv );
	// in windows. On a wall at a slant a pixel's much longer one way: it's looked at a few times that way
	float wide = length( right * gmx_glowWindows.xy ), high = length( down * gmx_glowWindows.xy );
	float2 along = wide > high ? right : down;
	int taps = int( clamp( ceil( max( wide, high ) * 2.0 ), 1.0, 8.0 ) );
	if ( wide > high )
		right /= taps;
	else
		down /= taps;
	// where a window is still about as small as a pixel as many glow as are lit, or they'd flicker as the eye moves
	float pixel = max( min( wide, high ), max( wide, high ) / taps ), even = smoothstep( 0.4, 0.85, pixel ), some = gmx_glowColour.w;
	if ( even > 0.0 )
	{
		// a few pixels wide, or those would flicker instead
		float size = max( log2( max( wide, high ) * 3.0 ), 0.0 ), whole = exp2( floor( size ) );
		float2 windows = uv * gmx_glowWindows.xy;
		some = min( some * lerp( GmxGlowParts( windows, whole, wall ), GmxGlowParts( windows, whole * 2.0, wall ), frac( size ) ), 1.0 );
	}
	float3 colour = float3( 0.0, 0.0, 0.0 );
	for ( int k = 0; k < taps; k++ )
	{
		float2 at = uv + along * ( ( k + 0.5 ) / taps - 0.5 );
		colour += gmx_glowMask.SampleGrad( at, right, down ).rgb * lerp( GmxGlowLit( at, wall ), some, even );
	}
	return colour * gmx_glowColour.rgb / taps;
}

// What the lit windows give the wall round them, as far as the next ones, and what comes from the walls across the street
float3 GmxGlowAround( float2 uv, float alpha, float3 toEye )
{
	if ( GMX_GLOW == 2 )
		return GmxGlowFar( uv, alpha, toEye, 1.0 ) * ( GMX_GLOW_ROUND_MEAN + GMX_GLOW_ACROSS );
	if ( gmx_glowColour.w * gmx_glowWindows.w <= 0.0 )
		return float3( 0.0, 0.0, 0.0 );
	float2 windows = uv * gmx_glowWindows.xy, one = 1.0 / gmx_glowWindows.xy;
	float3 mean = gmx_glowMask.SampleLevel( uv, 16.0 ).rgb * gmx_glowColour.w;
	float pixel = max( length( ddx( windows ) ), length( ddy( windows ) ) ), even = smoothstep( 0.4, 0.85, pixel );
	float3 light = mean * GMX_GLOW_ROUND_MEAN;
	if ( even < 1.0 )
	{
		uint wall = GmxGlowNumbered() ? uint( alpha * 255.0 + 0.5 ) : 255u;
		float2 corner = floor( windows - 0.5 ), between = smoothstep( 0.0, 1.0, windows - 0.5 - corner );
		float3 near = float3( 0.0, 0.0, 0.0 );
		for ( int k = 0; k < 4; k++ )
		{
			float2 which = float2( k & 1, k >> 1 ), middle = corner + 0.5 + which, close = 1.0 - ( windows - middle ) * ( windows - middle );
			float2 share = lerp( 1.0 - between, between, which ), at = middle * one;
			float much = lerp( share.x * share.y, close.x * close.x * close.y * close.y, GMX_GLOW_CLOSE );
			near += gmx_glowMask.SampleGrad( at, float2( one.x, 0.0 ), float2( 0.0, one.y ) ).rgb * ( much * GmxGlowLit( at, wall ) );
		}
		light = lerp( near * GMX_GLOW_ROUND, light, even );
	}
	return ( light + mean * GMX_GLOW_ACROSS ) * gmx_glowColour.rgb * gmx_glowWindows.w;
}

#endif // GMX_GLOW_SLANG
