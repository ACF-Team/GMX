#version 450
// An editor's marks: faces as triangles, edges as strips and vertices as dots, both as wide as they're asked for in pixels

layout( push_constant ) uniform Marks
{
	mat4 toClip;	// rows, depth 1 near and 0 far
	vec2 pixel;		// one in clip space
	float size;
	float nearer;	// a share of the depth
	float push;		// added to it
	float fade;
	int reversed;
	int linear;		// the target takes linear colours
};

layout( location = 0 ) in vec3 place;
layout( location = 1 ) in vec4 tint;
#ifdef LINES
layout( location = 2 ) in vec3 placeTo;
layout( location = 3 ) in vec4 tintTo;
#endif

layout( location = 0 ) out vec4 color;
layout( location = 1 ) out vec3 across;

vec4 Clip( vec3 p )
{
	vec4 clip = vec4( p, 1.0 ) * toClip;
	clip.z += clip.z * nearer + push * clip.w;
	return clip;
}

void main()
{
	color = tint;
	across = vec3( 0.0, 0.0, size );
	vec4 at = Clip( place );
#ifdef DOTS
	const vec2 corners[6] = vec2[]( vec2( -1, -1 ), vec2( 1, -1 ), vec2( 1, 1 ), vec2( -1, -1 ), vec2( 1, 1 ), vec2( -1, 1 ) );
	across.xy = corners[gl_VertexIndex];
	at.xy += across.xy * pixel * size * 0.5 * at.w;
#endif
#ifdef LINES
	vec4 to = Clip( placeTo );
	const float near = 1.0e-3;
	if ( at.w < near && to.w < near )
	{
		gl_Position = vec4( 0.0, 0.0, -1.0, 1.0 );
		return;
	}
	if ( at.w < near )
		at = mix( at, to, ( near - at.w ) / ( to.w - at.w ) );
	else if ( to.w < near )
		to = mix( to, at, ( near - to.w ) / ( at.w - to.w ) );
	vec2 along = ( to.xy / to.w - at.xy / at.w ) / pixel;
	float len = length( along );
	along = len > 0.0 ? along / len : vec2( 1, 0 );
	const vec2 corners[6] = vec2[]( vec2( 0, -1 ), vec2( 1, -1 ), vec2( 1, 1 ), vec2( 0, -1 ), vec2( 1, 1 ), vec2( 0, 1 ) );
	vec2 corner = corners[gl_VertexIndex];
	color = mix( tint, tintTo, corner.x );
	at = mix( at, to, corner.x );
	at.xy += vec2( -along.y, along.x ) * corner.y * pixel * size * 0.5 * at.w;
#endif
	color.a *= fade;
	if ( linear != 0 )
		color.rgb = pow( color.rgb, vec3( 2.2 ) );
	if ( reversed == 0 )
		at.z = at.w - at.z;
	// as the surfaces they're on: d3d9 samples pixels at their corner
	at.xy += vec2( 0.5, -0.5 ) * pixel * at.w;
	gl_Position = at;
}
