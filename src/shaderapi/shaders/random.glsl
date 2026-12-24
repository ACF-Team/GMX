uvec3 Random( uvec3 v )
{
	// pcg3d, M. Jarzynski and M. Olano
	v = v * 1664525u + 1013904223u;
	v.x += v.y * v.z;
	v.y += v.z * v.x;
	v.z += v.x * v.y;
	v ^= v >> 16u;
	v.x += v.y * v.z;
	v.y += v.z * v.x;
	v.z += v.x * v.y;
	return v;
}

vec3 Random01( uvec3 v )
{
	return vec3( Random( v ) >> 8u ) / 16777216.0;
}
