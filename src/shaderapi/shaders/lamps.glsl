// What lamps.vert and lamps.frag share

// vklamps.cpp's, see GmxLampKind
struct Kind
{
	float light[3];
	float constant, linear, quadratic, cap;
	float fadeFrom, fadeTo;
	float inner, outer, exponent;
	float ahead, down, behind;
	float flux, wallFlux, most;
	float lit, bright;
};
// GmxLamp
struct Lamp
{
	float x, y, foot;
	uint what, more;
};
layout( buffer_reference, std430, buffer_reference_align = 16 ) readonly buffer Kinds { Kind kinds[]; };
layout( buffer_reference, std430, buffer_reference_align = 4 ) readonly buffer Lamps { Lamp lamps[]; };

layout( push_constant ) uniform Constants
{
	Kinds kinds;
	Lamps lamps;
	vec2 corner;		// the least x and y of what's drawn into, in the world
	vec2 size;
	float texel;
	int far;			// a square that's only seen from far off
};
