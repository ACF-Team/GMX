#version 460
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference2 : require
#extension GL_EXT_buffer_reference_uvec2 : require
// Street lamps as squares on a map of their light from above, one an instance. lamps.frag has what they give

// vklamps.cpp's
struct Kind
{
	vec3 light;			// on the ground right under it
	float high;
	float reach;		// along the ground
	float flux;			// all of it on the ground, and what walls facing it would get
	float wallFlux;
	float back;			// what goes behind the post, of what goes to the front
};
struct Lamp
{
	float x, y, foot;	// under its light
	uint what;			// its kind, from the 8th bit its number, 0 to 65535, and from the 24th which way its front is, in 256ths of a turn
};
layout( buffer_reference, std430, buffer_reference_align = 16 ) readonly buffer Kinds { Kind kinds[]; };
layout( buffer_reference, std430, buffer_reference_align = 16 ) readonly buffer Lamps { Lamp lamps[]; };

layout( push_constant ) uniform Constants
{
	Kinds kinds;
	Lamps lamps;
	vec2 corner;		// the least x and y of what's drawn into, in the world
	vec2 size;
	float texel;
	float amount;		// how many of them are lit
	int whole;			// they're smaller than its texels
};

layout( location = 0 ) out vec2 away;
layout( location = 1 ) flat out float foot;
layout( location = 2 ) flat out uint kind;
layout( location = 3 ) flat out vec2 front;

void main()
{
	const vec2 corners[6] = vec2[]( vec2( -1, -1 ), vec2( 1, -1 ), vec2( 1, 1 ), vec2( -1, -1 ), vec2( 1, 1 ), vec2( -1, 1 ) );
	Lamp lamp = lamps.lamps[gl_InstanceIndex];
	kind = lamp.what & 255u;
	foot = lamp.foot;
	float turn = float( lamp.what >> 24 ) * ( 6.2831853 / 256.0 );
	front = vec2( cos( turn ), sin( turn ) );
	away = corners[gl_VertexIndex] * ( whole != 0 ? texel : kinds.kinds[kind].reach + texel );
	gl_Position = vec4( ( vec2( lamp.x, lamp.y ) - corner + away ) / size * 2.0 - 1.0, 0.0, 1.0 );
	if ( ( float( lamp.what >> 8 & 0xffffu ) + 0.5 ) / 65536.0 >= amount )
		gl_Position = vec4( 2.0, 2.0, 2.0, 1.0 );
}
