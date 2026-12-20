#version 450

layout( push_constant ) uniform Push
{
	vec4 src;	// uv offset xy, scale zw
} p;

layout( location = 0 ) out vec2 uv;

void main()
{
	vec2 t = vec2( ( gl_VertexIndex << 1 ) & 2, gl_VertexIndex & 2 );
	uv = p.src.xy + t * p.src.zw;
	gl_Position = vec4( t * 2.0 - 1.0, 0.0, 1.0 );
}
