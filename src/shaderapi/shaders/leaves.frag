#version 460
#extension GL_GOOGLE_include_directive : require
#include "leaves.glsl"

layout( set = 0, binding = 0 ) uniform sampler2D leaf;

layout( location = 0 ) in vec2 at;
layout( location = 1 ) in float depth;
layout( location = 2 ) flat in float share;

layout( location = 0 ) out vec4 taken;

// How much of the light one leaf takes
const float LEAF = 0.8;

void main()
{
	float all = -log( 1.0 - LEAF * texture( leaf, at ).a ) * share, turn = depth * ( 6.2831853 / LEAVES_ROUND );
	taken = all * vec4( 1.0, cos( turn ), sin( turn ), depth / 65536.0 );
}
