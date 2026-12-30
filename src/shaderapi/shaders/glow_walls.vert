#version 460
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference2 : require
#extension GL_EXT_buffer_reference_uvec2 : require
#extension GL_GOOGLE_include_directive : require
// Glowing walls as rectangles on the map of light from above, one an instance: the ground in front of them. glow_walls.frag has
// what they give

#include "glow_walls.glsl"

layout( location = 0 ) out vec2 at;			// along the wall from its start, and out from it. A box: from its middle, along its sides
layout( location = 1 ) flat out int instance;
layout( location = 3 ) flat out vec3 mean;
layout( location = 4 ) flat out float reach;
layout( location = 2 ) flat out float whole;	// where it reaches less far than a texel, all its light for each unit along it, else 0

void main()
{
	const vec2 corners[6] = vec2[]( vec2( 0, 0 ), vec2( 1, 0 ), vec2( 1, 1 ), vec2( 0, 0 ), vec2( 1, 1 ), vec2( 0, 1 ) );
	instance = gl_InstanceIndex;
	Wall w = WallAt( instance );
	const bool box = ( w.what & BOX ) != 0u;
	const float len = box ? 1.0 : max( distance( w.from, w.to ), 1.0 );
	mean = Glow( w, box ? 2.0 * max( w.to.x, w.to.y ) : len, reach );
	gl_Position = vec4( 2.0, 2.0, 2.0, 1.0 );
	at = vec2( 0.0 );
	whole = 0.0;
	if ( reach <= 1.0 )
		return;
	const vec2 along = box ? vec2( cos( w.texel.z ), sin( w.texel.z ) ) : ( w.to - w.from ) / len;
	const vec2 outward = box ? vec2( -along.y, along.x ) : vec2( along.y, -along.x );
	float wide = reach + texel;
	if ( far != 0 && texel > reach * 0.7 )
	{
		wide = texel;
		for ( int i = 0; i < 16; i++ )
		{
			const float d = ( float( i ) + 0.5 ) * reach / 16.0;
			whole += Sheet( w.low, w.high, d ) * Edge( vec2( 0.0, d ), reach ) * reach / 16.0;
		}
	}
	const vec2 low = box ? -w.to - wide : vec2( -wide, -texel ), high = box ? w.to + wide : vec2( len + wide, wide );
	at = mix( low, high, corners[gl_VertexIndex] );
	gl_Position = vec4( ( w.from + along * at.x + outward * at.y - corner ) / size * 2.0 - 1.0, 0.0, 1.0 );
}
