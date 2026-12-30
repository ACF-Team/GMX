#version 460
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference2 : require
#extension GL_EXT_buffer_reference_uvec2 : require
#extension GL_GOOGLE_include_directive : require
// What a lamp adds to the map of their light from above. Sums, lamps_keep.comp takes them apart

#include "lamps.glsl"

layout( location = 0 ) in vec2 away;
layout( location = 1 ) flat in vec2 heights;
layout( location = 2 ) flat in uint kind;
layout( location = 3 ) flat in vec2 front;
layout( location = 4 ) flat in int whole;

layout( location = 0 ) out vec4 light;	// rgb on what faces up, w where the lamp's foot is, times how bright that is
layout( location = 1 ) out vec4 from;	// on walls that face along x, against it, along y and against it
layout( location = 2 ) out vec4 high;	// x how high the lamp is, the same way, y what walls get in all

// world/lamp_light.cpp's Shine
float Shine( vec2 at, float up, Kind k )
{
	float d = sqrt( dot( at, at ) + up * up ), fall = min( d, k.cap ), ahead = dot( at, front ) / d;
	float bright = up / ( d * max( k.constant + fall * ( k.linear + fall * k.quadratic ), 1e-6 ) );
	float left = clamp( ( k.fadeTo - d ) / ( k.fadeTo - k.fadeFrom ), 0.0, 1.0 );
	bright *= left * left * left * ( left * ( left * 6.0 - 15.0 ) + 10.0 ) * mix( k.behind, 1.0, smoothstep( -0.6, 0.1, ahead ) );
	if ( k.outer > -1.5 )
	{
		float cone = max( ahead * k.ahead + up / d * k.down, 0.0 );
		bright *= cone * pow( clamp( ( cone - k.outer ) / max( k.inner - k.outer, 1e-4 ), 0.0, 1.0 ), k.exponent );
	}
	return bright;
}

void main()
{
	Kind k = kinds.kinds[kind];
	const vec3 colour = vec3( k.light[0], k.light[1], k.light[2] ) * k.bright;
	float up = 0.0, walls = 0.0;
	vec2 way = vec2( 0.0 );
	if ( whole != 0 )
	{
		// all its light, shared between the four texels it's nearest to
		vec2 near = max( 1.0 - abs( away ) / texel, 0.0 );
		float share = near.x * near.y / ( texel * texel );
		up = k.flux * share;
		walls = k.wallFlux * share;
	}
	else
	{
		for ( int i = 0; i < 16; i++ )
		{
			vec2 at = away + ( vec2( i & 3, i >> 2 ) - 1.5 ) * 0.25 * texel;
			float here = Shine( at, heights.y, k ) / 16.0;
			up += here;
			way -= at * ( here / heights.y );
			walls += length( at ) * ( here / heights.y );
		}
	}
	float bright = dot( colour, vec3( 0.2126, 0.7152, 0.0722 ) );
	light = vec4( min( colour * up, vec3( 6e4 ) ), bright * up * heights.x * ( 1.0 / 64.0 ) );
	from = max( vec4( way.x, -way.x, way.y, -way.y ), 0.0 ) * bright;
	high = vec4( up * heights.y * ( 1.0 / 64.0 ), walls, 0.0, 0.0 ) * bright;
}
