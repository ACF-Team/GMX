#version 460
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference2 : require
#extension GL_EXT_buffer_reference_uvec2 : require
// What a street lamp adds to the map of their light from above. Sums, lamps_keep.comp takes them apart

struct Kind
{
	vec3 light;
	float high;
	float reach;
	float flux;
	float wallFlux;
	float back;
	float amount;
};
layout( buffer_reference, std430, buffer_reference_align = 16 ) readonly buffer Kinds { Kind kinds[]; };
layout( buffer_reference, std430, buffer_reference_align = 16 ) readonly buffer Lamps { uint unused[]; };

layout( push_constant ) uniform Constants
{
	Kinds kinds;
	Lamps lamps;
	vec2 corner;
	vec2 size;
	float texel;
	int far;
};

layout( location = 0 ) in vec2 away;
layout( location = 1 ) flat in float foot;
layout( location = 2 ) flat in uint kind;
layout( location = 3 ) flat in vec2 front;
layout( location = 4 ) flat in int whole;

layout( location = 0 ) out vec4 light;	// rgb on what faces up, w where the lamp's foot is, times how bright that is
layout( location = 1 ) out vec4 from;	// on walls that face along x, against it, along y and against it
layout( location = 2 ) out vec4 high;	// x how high the lamp is, the same way, y what walls get in all

// world/lamp_light.cpp's LampPool
float Pool( vec2 at, Kind k )
{
	float off = dot( at, at ), t = off / ( k.high * k.high ), edge = max( 1.0 - off / ( k.reach * k.reach ), 0.0 );
	float ahead = dot( at, front ) / sqrt( off + k.high * k.high );
	return min( 1.0 + t, 8.0 ) / ( ( 1.0 + t ) * ( 1.0 + t ) ) * edge * edge * mix( k.back, 1.0, smoothstep( -0.6, 0.1, ahead ) );
}

void main()
{
	Kind k = kinds.kinds[kind];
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
			float here = Pool( at, k ) / 16.0;
			up += here;
			way -= at * ( here / k.high );
			walls += length( at ) * ( here / k.high );
		}
	}
	float bright = dot( k.light, vec3( 0.2126, 0.7152, 0.0722 ) );
	light = vec4( k.light * up, bright * up * foot * ( 1.0 / 64.0 ) );
	from = max( vec4( way.x, -way.x, way.y, -way.y ), 0.0 ) * bright;
	high = vec4( up * k.high * ( 1.0 / 64.0 ), walls, 0.0, 0.0 ) * bright;
}
