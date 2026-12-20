#version 450

layout( set = 0, binding = 0 ) uniform sampler2D backBuffer;
layout( set = 0, binding = 1 ) uniform Ramp
{
	vec4 ramp[256];
};

layout( location = 0 ) in vec2 uv;
layout( location = 0 ) out vec4 color;

void main()
{
	vec4 c = texture( backBuffer, uv );
	// the display looks up the 8 bit value
	uvec3 i = uvec3( clamp( c.rgb, 0.0, 1.0 ) * 255.0 + 0.5 );
	color = vec4( ramp[i.r].r, ramp[i.g].g, ramp[i.b].b, c.a );
}
