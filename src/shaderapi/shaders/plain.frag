#version 450
// World surfaces in one colour, or as if of clay, lit from beside the eye

layout( push_constant ) uniform Look
{
	vec4 tint;		// linear when the target is sRGB
	vec4 view;		// half its width and height one unit away, then the picture's size
	float range;	// what depth 0 to 1 is in an orthographic view, negative when it's reversed. 0 for perspective
	int clay;
};

layout( location = 0 ) out vec4 color;

void main()
{
	color = tint;
	if ( clay == 0 )
		return;
	vec2 at = vec2( gl_FragCoord.x / view.z * 2.0 - 1.0, 1.0 - gl_FragCoord.y / view.w * 2.0 ) * view.xy;
	float away = 1.0 / gl_FragCoord.w;
	vec3 place = range != 0.0 ? vec3( at, -gl_FragCoord.z * range ) : vec3( at * away, -away );
	vec3 out_ = normalize( cross( dFdx( place ), dFdy( place ) ) );
	if ( dot( out_, range != 0.0 ? vec3( 0, 0, -1 ) : place ) > 0.0 )
		out_ = -out_;
	float light = 0.4 + 0.7 * max( dot( out_, normalize( vec3( -0.35, 0.55, 0.75 ) ) ), 0.0 );
	color.rgb *= light;
}
