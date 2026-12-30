#version 460
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference2 : require
#extension GL_EXT_buffer_reference_uvec2 : require
#extension GL_GOOGLE_include_directive : require
// What a glowing wall adds to the map of light from above, as lamps.frag does. Close by each of its windows that's lit on its own

#include "glow_walls.glsl"

layout( location = 0 ) in vec2 at;
layout( location = 1 ) flat in int instance;
layout( location = 2 ) flat in float whole;
layout( location = 3 ) flat in vec3 mean;
layout( location = 4 ) flat in float reach;

layout( location = 0 ) out vec4 light;
layout( location = 1 ) out vec4 from;
layout( location = 2 ) out vec4 over;

// How far from a wall its windows can be told apart, in units
const float WINDOWS_END = 700.0;

// How much of a sheet there is from one place along it to another, as seen from the ground
float Along( float start, float end, float s, float away2 )
{
	const float a = start - s, b = end - s;
	return 0.5 * ( b * inversesqrt( b * b + away2 ) - a * inversesqrt( a * a + away2 ) );
}

float Pane( float start, float end, float low, float high, float s, float d )
{
	const float middle = ( low + high ) * 0.5;
	return Sheet( low, high, d ) * Along( start, end, s, d * d + middle * middle );
}

// gmx_glow_shared.slang's GmxGlowNumber
float Number( int repeatX, int repeatY, uint window, uint wall )
{
	uint h = uint( repeatX ) * 0x1F123BB5u ^ uint( repeatY ) * 0x5F356495u ^ ( window | wall << 8 ) * 0x9E3779B9u;
	h = ( h ^ ( h >> 15 ) ) * 0x2C1B3C6Du;
	h = ( h ^ ( h >> 12 ) ) * 0x297A2D39u;
	h ^= h >> 15;
	return float( h >> 8 ) * ( 1.0 / 16777216.0 );
}

// What the windows nearest to a place on the ground give more or less than they do on average
vec3 Windows( Wall w, float len, float s, float d )
{
	// a Light of its own would be all of its windows for each pixel
	const uint which = w.what & 255u;
	const vec2 grid = vec2( lights.lights[which].across, lights.lights[which].down );
	const vec3 even = lights.lights[which].mean;
	const float amount = lights.lights[which].amount;
	const float across = grid.x * abs( w.texel[1] - w.texel[0] ), down = grid.y * abs( w.texel[3] - w.texel[2] );
	if ( grid.x < 1.0 || across < 0.1 || down < 0.1 )
		return vec3( 0.0 );
	const float wide = len / across, high = ( w.high - w.low ) / down;
	const float way = sign( w.texel[1] - w.texel[0] ), first = w.texel[0] * grid.x, bottom = w.texel[3] * grid.y;
	const int middle = int( floor( s / wide ) );
	vec3 sum = vec3( 0.0 );
	for ( int row = 0; row < 4 && float( row ) < down - 0.01; row++ )
	{
		const float low = w.low + float( row ) * high, top = min( low + high, w.high );
		// v goes down
		const int y = int( floor( bottom - 0.5 - float( row ) ) );
		for ( int i = -3; i <= 3; i++ )
		{
			const int column = middle + i;
			const float start = float( column ) * wide;
			if ( start < -0.01 * wide || start + 0.5 * wide > len )
				continue;
			const int x = int( floor( first + way * ( float( column ) + 0.5 ) ) );
			const int columns = int( grid.x ), rows = int( grid.y );
			const int repeatX = int( floor( float( x ) / grid.x ) ), repeatY = int( floor( float( y ) / grid.y ) );
			const uint window = lights.lights[which].windows[( y - repeatY * rows ) * columns + x - repeatX * columns];
			const bool lit = Number( repeatX, repeatY, window >> 24, w.what >> 8 & 255u ) < amount;
			const vec3 root = vec3( window & 255u, window >> 8 & 255u, window >> 16 & 255u ) / 255.0;
			sum += ( ( lit ? root * root : vec3( 0.0 ) ) - even * amount ) * Pane( start, start + wide, low, top, s, d );
		}
	}
	return sum;
}

// What a box's two sides that face there give, one unit bright, and which way it comes from
float Box( vec2 half_, float low, float high, vec2 p, out vec2 way )
{
	const vec2 off = max( abs( p ) - half_, 0.0 );
	const float x = off.x > 0.0 ? Pane( -half_.y, half_.y, low, high, p.y, off.x ) : 0.0, y = off.y > 0.0 ? Pane( -half_.x, half_.x, low, high, p.x, off.y ) : 0.0;
	way = -sign( p ) * vec2( x, y ) / max( x + y, 1e-6 );
	return x + y;
}

void main()
{
	Wall w = WallAt( instance );
	const bool box = ( w.what & BOX ) != 0u;
	const float len = max( distance( w.from, w.to ), 1.0 );
	const vec2 along = box ? vec2( cos( w.texel.z ), sin( w.texel.z ) ) : ( w.to - w.from ) / len;
	const vec2 outward = box ? vec2( -along.y, along.x ) : vec2( along.y, -along.x );
	vec3 sum = vec3( 0.0 );
	vec2 way = vec2( 0.0, -1.0 );
	float away = 0.0;
	if ( whole > 0.0 )
	{
		away = reach * 0.3;
		if ( box )
		{
			// over the box and a bit round it, a texel smoother
			const vec2 half_ = w.to + away;
			const vec2 there = max( min( at + 0.5 * texel, half_ ) - max( at - 0.5 * texel, -half_ ), 0.0 ) / texel;
			sum = mean * whole * ( w.to.x + w.to.y ) / ( half_.x * half_.y ) * there.x * there.y;
		}
		else
		{
			const float there = max( min( at.x + 0.5 * texel, len ) - max( at.x - 0.5 * texel, 0.0 ), 0.0 ) / texel;
			sum = mean * whole * there * max( 1.0 - abs( at.y ) / texel, 0.0 ) / texel;
		}
	}
	else if ( box )
	{
		const int taps = far != 0 ? 4 : 1;
		for ( int i = 0; i < taps * taps; i++ )
		{
			const vec2 p = at + ( ( vec2( i % taps, i / taps ) + 0.5 ) / float( taps ) - 0.5 ) * texel;
			vec2 unused;
			sum += mean * Box( w.to, w.low, w.high, p, unused ) * Edge( max( abs( p ) - w.to, 0.0 ), reach ) / float( taps * taps );
		}
		Box( w.to, w.low, w.high, at, way );
		away = max( length( max( abs( at ) - w.to, 0.0 ) ), 4.0 );
	}
	else
	{
		// smooth further out
		const int taps = far != 0 ? 4 : at.y < 3.0 * texel ? 2 : 1;
		for ( int i = 0; i < taps * taps; i++ )
		{
			const vec2 p = at + ( ( vec2( i % taps, i / taps ) + 0.5 ) / float( taps ) - 0.5 ) * texel;
			// what's under the wall itself is as at its foot, for the texels it goes through
			const float d = max( p.y, 4.0 );
			const float edge = Edge( vec2( max( max( -p.x, p.x - len ), 0.0 ), d ), reach );
			if ( edge <= 0.0 )
				continue;
			vec3 here = mean * Pane( 0.0, len, w.low, w.high, p.x, d );
			if ( far == 0 && d < WINDOWS_END )
				here = max( here + Windows( w, len, p.x, d ) * lights.lights[w.what & 255u].tint * smoothstep( WINDOWS_END, WINDOWS_END * 0.6, d ), 0.0 );
			sum += here * edge / float( taps * taps );
		}
		away = max( at.y, 4.0 );
	}
	sum *= strength;
	const float bright = dot( sum, vec3( 0.2126, 0.7152, 0.0722 ) );
	// as from a lamp: near a high wall what counts is its lower part. It lights what's higher than itself too
	const float middle = clamp( ( w.low + min( w.high, w.low + 2.0 * away + 64.0 ) ) * 0.5, 32.0, 4096.0 ), aside = min( away / middle, 3.0 );
	way = whole > 0.0 ? vec2( 0.0 ) : ( along * way.x + outward * way.y ) * aside;
	light = vec4( sum, bright * ( w.foot + base ) * ( 1.0 / 64.0 ) );
	from = max( vec4( way.x, -way.x, way.y, -way.y ), 0.0 ) * bright;
	over = vec4( ( middle + 0.5 * reach ) * ( 1.0 / 64.0 ), aside, 0.0, 0.0 ) * bright;
}
