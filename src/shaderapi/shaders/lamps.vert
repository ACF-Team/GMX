#version 460
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference2 : require
#extension GL_EXT_buffer_reference_uvec2 : require
#extension GL_GOOGLE_include_directive : require
// Lamps as squares on a map of their light from above, one an instance. lamps.frag has what they give

#include "lamps.glsl"

layout( location = 0 ) out vec2 away;
layout( location = 1 ) flat out vec2 heights;	// of the ground, and of the light over it
layout( location = 2 ) flat out uint kind;
layout( location = 3 ) flat out vec2 front;
layout( location = 4 ) flat out int whole;	// smaller than its texels

void main()
{
	const vec2 corners[6] = vec2[]( vec2( -1, -1 ), vec2( 1, -1 ), vec2( 1, 1 ), vec2( -1, -1 ), vec2( 1, 1 ), vec2( -1, 1 ) );
	Lamp lamp = lamps.lamps[gl_InstanceIndex];
	kind = lamp.what & 0xffffu;
	heights = vec2( lamp.foot, float( lamp.more & 0xffffu ) * 0.25 );
	float turn = float( lamp.more >> 16 ) * ( 6.2831853 / 65536.0 ), end = kinds.kinds[kind].fadeTo;
	float reach = sqrt( max( end * end - heights.y * heights.y, 0.0 ) );
	front = vec2( cos( turn ), sin( turn ) );
	whole = far != 0 && texel > reach * 0.7 ? 1 : 0;
	away = corners[gl_VertexIndex] * ( whole != 0 ? texel : reach + texel );
	gl_Position = vec4( ( vec2( lamp.x, lamp.y ) - corner + away ) / size * 2.0 - 1.0, 0.0, 1.0 );
	if ( ( float( lamp.what >> 16 ) + 0.5 ) / 65536.0 >= kinds.kinds[kind].lit )
		gl_Position = vec4( 2.0, 2.0, 2.0, 1.0 );
}
