#version 450
// An editor's marks, dots round

layout( location = 0 ) in vec4 tint;
layout( location = 1 ) in vec3 across;
layout( location = 0 ) out vec4 color;

void main()
{
	color = tint;
#ifdef DOTS
	float edge = ( 1.0 - length( across.xy ) ) * across.z * 0.5 + 0.5;
	if ( edge <= 0.0 )
		discard;
	color.a *= min( edge, 1.0 );
#endif
}
