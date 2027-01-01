#version 460
#extension GL_GOOGLE_include_directive : require
#include "leaves.glsl"

layout( location = 0 ) in vec3 position;
layout( location = 1 ) in vec2 uv;
layout( location = 2 ) in vec4 plant;	// plants.comp's put

layout( location = 0 ) out vec2 at;
layout( location = 1 ) out float depth;
layout( location = 2 ) flat out float share;

void main()
{
	// common_vs_fxc.slang's GmxPlace
	float n = mod( plant.w - 2.0, 16384.0 ), size = floor( n / 128.0 ), turn = ( n - size * 128.0 ) * ( 6.2831853 / 128.0 );
	vec2 way = vec2( cos( turn ), sin( turn ) );
	vec3 place = vec3( position.x * way.x - position.y * way.y, position.x * way.y + position.y * way.x, position.z ) * ( 0.25 + size / 64.0 );
	vec4 world = vec4( place + plant.xyz + eye.xyz, 1.0 );
	// one between two levels of detail is in both, a part in each
	float blend = floor( ( plant.w - 2.0 ) / 16384.0 );
	share = blend < 16.0 ? 1.0 - blend / 16.0 : blend / 16.0 - 1.0;
	at = uv;
	depth = dot( along, world );
	gl_Position = vec4( dot( across, world ) * 2.0 - 1.0, dot( down, world ) * 2.0 - 1.0, 0.5, 1.0 );
}
