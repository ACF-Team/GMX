// Walls that glow and what their light is, for glow_walls.vert and glow_walls.frag

// gmx_shaderapi.h's GmxGlowWall
struct PackedWall
{
	vec2 from;
	uint rest[5];
	uint what;
};
struct Wall
{
	vec2 from, to;		// from the corner of what it's in. Its outer side is on the right, going from one to the other. A box: its middle and half
						// its sides
	float low, high;	// over the ground
	float foot;			// the ground's height
	vec4 texel;			// u at from and at to, v at high and at low. A box: how much of it glows like each of its lights, and which way its first
						// side goes
	uint what;			// its light, from the 8th bit its wall's number, from the 16th a box's second light, and BOX
};
const uint BOX = 1u << 31;
// Light on the ground that doesn't show
const float FAINT = 0.0015;

// GmxGlowLight
struct Light
{
	vec3 tint;
	float amount;		// how many of its windows are lit
	vec3 mean;			// the mask's colour
	float reach;
	float across, down;	// its windows, 0 where there are too many to tell apart
	vec2 unused;
	uint windows[256];	// the roots of their colours a byte each, then their alpha
};
layout( buffer_reference, std430, buffer_reference_align = 4 ) readonly buffer Walls { PackedWall walls[]; };
layout( buffer_reference, std430, buffer_reference_align = 16 ) readonly buffer Lights { Light lights[]; };

layout( push_constant ) uniform Constants
{
	Walls walls;
	Lights lights;
	vec2 corner;		// the least x and y of what's drawn into, from the corner of what they're in
	vec2 size;
	float texel;
	float base;			// that corner's height
	float strength;
	int far;			// a square that's only seen from far off
};

Wall WallAt( int index )
{
	const PackedWall p = walls.walls[index];
	Wall w;
	w.from = p.from;
	w.to = unpackHalf2x16( p.rest[0] );
	w.what = p.what;
	if ( ( w.what & BOX ) == 0u )
		w.to += w.from;
	const vec2 heights = unpackHalf2x16( p.rest[1] ), next = unpackHalf2x16( p.rest[2] ), after = unpackHalf2x16( p.rest[3] );
	w.foot = next.x;
	w.low = heights.x - w.foot;
	w.high = heights.y - w.foot;
	w.texel = vec4( next.y, after, unpackHalf2x16( p.rest[4] ).x );
	return w;
}

// What one of its materials looks like on average
vec3 Mean( uint light )
{
	return lights.lights[light].tint * lights.lights[light].mean * lights.lights[light].amount;
}

// The wall's light, and how far it goes: as far as its material says, or less where it's too faint there to see
vec3 Glow( Wall w, float len, out float reach )
{
	const uint one = w.what & 255u;
	vec3 mean = Mean( one );
	reach = lights.lights[one].reach;
	if ( ( w.what & BOX ) != 0u )
	{
		const uint other = w.what >> 16 & 255u;
		mean = mean * w.texel.x + Mean( other ) * w.texel.y;
		reach = max( reach, lights.lights[other].reach );
	}
	// far off it's about this over the distance cubed
	const float all = strength * dot( mean, vec3( 0.2126, 0.7152, 0.0722 ) ) * len * 0.25 * ( w.high * w.high - w.low * w.low );
	reach = min( reach, pow( max( all / FAINT, 0.0 ), 1.0 / 3.0 ) );
	return mean;
}

// How bright flat ground is that far in front of an endless sheet that's 1 all over, from one height to another over it
float Sheet( float low, float high, float d )
{
	return 0.5 * d * ( inversesqrt( d * d + low * low ) - inversesqrt( d * d + high * high ) );
}

// It ends at its reach. off: from its nearest place
float Edge( vec2 off, float reach )
{
	const float edge = max( 1.0 - dot( off, off ) / ( reach * reach ), 0.0 );
	return edge * edge;
}
