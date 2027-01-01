// Plants' leaves as the sun sees them, on a map of how much light they take, added up. gmx_sun.slang reads it

layout( push_constant ) uniform Constants
{
	vec4 across, down, along;	// rows taking a place in the frame to the map's u and v, and how far along the light it is
	vec4 eye;					// the frame's place the plants' are from
};

// Depths go round on a circle: how far apart they are is as exact far from the map's middle as near it
const float LEAVES_ROUND = 8192.0;
