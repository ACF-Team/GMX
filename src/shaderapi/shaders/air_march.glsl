// Going through the air from the eye. After air.glsl

struct Spot
{
	float h, mu;		// how high, and how far up the ray goes there
	vec3 up;
	vec3 way;			// the ray's, mirrored under the sea
	float part;			// what the sides leave
};

float SidePart( float at, float end, float fade )
{
	const float t = clamp( ( end - at ) / max( fade, 1e-6 ), 0.0, 1.0 );
	return t * t * ( 3.0 - 2.0 * t );
}

// Over flat land seen from high up it's flat too, the land goes on past where a planet's would end
float LandRadius( Atmosphere a )
{
	return int( a.size.z ) == FLAT ? a.extents.x : a.size.x;
}

Spot SpotIn( Atmosphere a, vec3 way, float t )
{
	Spot s;
#ifdef OVER_LAND
	const float r = LandRadius( a ) + a.up.w;
#else
	const float r = a.size.x + a.up.w;
#endif
	const float mu = dot( a.up.xyz, way );
	s.h = Climb( r, a.up.w, mu, t );
	s.up = normalize( a.up.xyz * r + way * t );
	s.mu = dot( s.up, way );
	s.way = way;
	s.part = 1.0;
	const int shape = int( a.size.z );
	// an eye under the sea is one over it that sees what the sea mirrors
	if ( ( shape == FLAT || shape == PLANET ) && s.h < 0.0 )
	{
		s.way = way - s.up * ( 2.0 * s.mu );
		s.mu = -s.mu;
		s.h = -s.h;
	}
	if ( shape == BOX || shape == ISLAND )
	{
		const vec3 at = vec3( dot( a.rows[0].xyz, way ), dot( a.rows[1].xyz, way ), dot( a.rows[2].xyz, way ) ) * t + vec3( a.rows[0].w, a.rows[1].w, a.rows[2].w );
		if ( shape == BOX )
			s.part = SidePart( abs( at.x ), a.extents.x, min( a.extents.w, a.extents.x ) ) * SidePart( abs( at.y ), a.extents.y, min( a.extents.w, a.extents.y ) ) *
				SidePart( abs( at.z ), a.extents.z, min( a.extents.w, a.extents.z ) );
		else
			s.part = SidePart( length( at ), a.extents.x, min( a.extents.w, a.extents.x ) );
		// as much under the sea as over it
		s.h = abs( s.h );
	}
	return s;
}

// Where a ray is in an atmosphere, and whether it ends on the ground. False when it's never in it
bool Span( Atmosphere a, vec3 way, out float from, out float to, out bool grounded )
{
	const float r = a.size.x + a.up.w, mu = dot( a.up.xyz, way );
	const int shape = int( a.size.z );
	grounded = false;
	if ( !Sphere( r, mu, a.size.x, a.up.w, a.size.y, from, to ) || to <= 0.0 )
		return false;
	from = max( from, 0.0 );
	if ( shape == FLAT || shape == PLANET )
	{
		float down, unused;
		if ( Sphere( r, mu, a.size.x, a.up.w, 0.0, down, unused ) && mu < 0.0 && down >= 0.0 )
		{
			grounded = true;
			to = down;
		}
		return to > from;
	}
	const vec3 at = vec3( a.rows[0].w, a.rows[1].w, a.rows[2].w ), along = vec3( dot( a.rows[0].xyz, way ), dot( a.rows[1].xyz, way ), dot( a.rows[2].xyz, way ) );
	if ( shape == BOX )
	{
		const vec3 over = 1.0 / mix( along, vec3( 1e-9 ), lessThan( abs( along ), vec3( 1e-9 ) ) );
		const vec3 p = ( -a.extents.xyz - at ) * over, q = ( a.extents.xyz - at ) * over, lo = min( p, q ), hi = max( p, q );
		from = max( from, max( lo.x, max( lo.y, lo.z ) ) );
		to = min( to, min( hi.x, min( hi.y, hi.z ) ) );
	}
	else
	{
		const float b = dot( at, along ), d = b * b - dot( at, at ) + a.extents.x * a.extents.x;
		if ( d <= 0.0 )
			return false;
		from = max( from, -b - sqrt( d ) );
		to = min( to, -b + sqrt( d ) );
	}
	return to > from;
}

vec3 StarWay( int s, vec3 p )
{
	return stars[s].way.w != 0.0 ? normalize( stars[s].way.xyz - p ) : stars[s].way.xyz;
}

// How much of a star's light gets through one atmosphere to a place, over a step of a ray
vec3 ToStar( Atmosphere a, Spot spot, vec3 p, vec3 way, vec3 star, float dt, float size )
{
	const float radius = a.size.x, top = a.size.y;
	const int shape = int( a.size.z );
	float h = spot.h, mu = dot( spot.up, star );
	if ( ( shape == BOX || shape == ISLAND ) && spot.part <= 0.0 )
		return vec3( 1.0 );
	if ( h > top )
	{
		float near, far;
		if ( !Sphere( radius + h, mu, radius, h, top, near, far ) || near < 0.0 )
			return vec3( 1.0 );
		mu = ( ( radius + h ) * mu + near ) / ( radius + top );
		h = top;
	}
	// the ground's shadow, spread over the step
	const float r = radius + h, more = 0.5 * dt;
	const float turn = ( dot( star, way ) - mu * spot.mu ) / r * more, climb = spot.mu * more;
	const float a0 = mu - turn - HorizonAt( radius, max( h - climb, 0.0 ) ), a1 = mu + turn - HorizonAt( radius, max( h + climb, 0.0 ) );
	const float least = min( a0, a1 ) - size, most = max( a0, a1 ) + size;
	const float lit = clamp( most / ( most - least ), 0.0, 1.0 );
	return lit > 0.0 ? ThroughAt( h, mu, radius, top, a.size.w ) * ( lit * lit * ( 3.0 - 2.0 * lit ) ) : vec3( 0.0 );
}

// Where a view's volume starts along a way, and how far it goes on: into the first atmosphere to its ground, or all the same
vec2 Reach( vec3 way )
{
	if ( volume.y >= 0.0 )
		return volume.xy;
	const Atmosphere a = airs[0];
	const float h = a.up.w, r = LandRadius( a ), b = dot( way, a.up.xyz ) * ( r + h ), down = max( -b, 0.0 );
	const float outer = ( h - a.size.y ) * ( h + a.size.y + 2.0 * r ), inner = h * ( h + 2.0 * r );
	if ( outer > 0.0 && ( b >= 0.0 || b * b <= outer ) )
		return vec2( 0.0, -volume.y );
	const float from = outer > 0.0 ? outer / ( down + sqrt( b * b - outer ) ) : 0.0;
	const float to = b < 0.0 && b * b >= inner ? inner / ( down + sqrt( b * b - inner ) ) : outer > 0.0 ? down : b < 0.0 ? sqrt( max( inner, 0.0 ) ) : volume.x;
	return vec2( from, max( to - from, -volume.y ) );
}

// One step of a ray, through the atmospheres from first on
void Go( vec3 way, float t, float dt, int first, int end, inout vec3 light, inout vec3 through )
{
	const vec3 p = way * t;
	vec3 gas = vec3( 0.0 ), haze = vec3( 0.0 ), lost = vec3( 0.0 ), each[AIRS];
	float forward = 0.0, blue = 0.0;
	Spot spots[AIRS];
	for ( int i = 0; i < count.x; i++ )
	{
		spots[i] = SpotIn( airs[i], way, t );
		each[i] = vec3( 0.0 );
		if ( i < first || i >= end || spots[i].part <= 0.0 || spots[i].h >= airs[i].size.y )
			continue;
		const Medium m = MediumAt( spots[i].h, airs[i].size.y, airs[i].size.w );
		// its table is for hundredths of its own height
		const float part = spots[i].part * 100.0 / airs[i].size.y;
		gas += m.gas * part;
		haze += m.haze * part;
		lost += m.lost * part;
		forward += m.haze.g * m.forward * part;
		blue += m.haze.g * m.blue * part;
		each[i] = ( m.gas + m.haze ) * part;
	}
	if ( lost.r + lost.g + lost.b <= 0.0 )
		return;
	forward /= max( haze.g, 1e-12 );
	blue /= max( haze.g, 1e-12 );
	vec3 give = night.rgb * ( gas + haze );
	for ( int s = 0; s < count.z; s++ )
	{
		const vec3 star = StarWay( s, p );
		const float c = dot( spots[0].way, star );
		vec3 straight = vec3( 1.0 ), again = vec3( 0.0 );
		for ( int i = 0; i < count.x; i++ )
		{
			straight *= ToStar( airs[i], spots[i], p, spots[i].way, star, dt, max( stars[s].light.w, SETTING ) );
			if ( each[i].g > 0.0 )
				again += each[i] * AgainAt( spots[i].h, dot( spots[i].up, star ), airs[i].size.y, airs[i].size.w );
		}
		// a surface gives back all of what falls on it here, not that over pi
		give += PI * stars[s].light.rgb * ( straight * ( gas * GasPhase( c ) + haze * HazePhase( c, forward, blue ) ) + again );
	}
	const vec3 left = exp( -lost * dt );
	light += through * give * ( 1.0 - left ) / max( lost, vec3( 1e-9 ) );
	through *= left;
}

vec3 GroundLight( int i, vec3 way, float t )
{
	const Atmosphere a = airs[i];
	const Spot spot = SpotIn( a, way, t );
	vec3 light = night.rgb;
	for ( int s = 0; s < count.z; s++ )
	{
		const vec3 star = StarWay( s, way * t );
		const float mu = dot( spot.up, star );
		light += stars[s].light.rgb * ( ThroughAt( 0.0, mu, a.size.x, a.size.y, a.size.w ) * max( mu, 0.0 ) + SkylightAt( 0.0, mu, a.size.y, a.size.w ) );
	}
	return light * ground.rgb;
}

// All of a ray through the atmospheres from first on. True when it ends on a ground
bool Look( vec3 way, int first, int end, float steps, inout vec3 light, inout vec3 through )
{
	float from = 1e30, to = 0.0;
	int lands = -1;
	float land = 1e30;
	for ( int i = first; i < end; i++ )
	{
		float a, b;
		bool grounded;
		if ( !Span( airs[i], way, a, b, grounded ) )
			continue;
		from = min( from, a );
		to = max( to, b );
		if ( grounded && b < land )
		{
			land = b;
			lands = i;
		}
	}
	to = min( to, land );
	if ( to <= from )
		return false;
	const Atmosphere a = airs[first];
	const float low = clamp( -( a.size.x + a.up.w ) * dot( a.up.xyz, way ), from, to );
	float t = from;
	for ( float i = 0.0; i < steps; i++ )
	{
		const float next = StepAt( i + 1.0, steps, from, to, low );
		Go( way, 0.5 * ( t + next ), next - t, first, end, light, through );
		t = next;
	}
	if ( lands < 0 )
		return false;
	light += through * GroundLight( lands, way, land );
	return true;
}

// The sky around the eye is kept by the way around and how far over or under the horizon. Around from the world's own
// axes: an atmosphere can spin
vec3 SkyAcross( Atmosphere a )
{
	const vec3 x = vec3( 1.0, 0.0, 0.0 ) - a.up.xyz * a.up.x, y = vec3( 0.0, 1.0, 0.0 ) - a.up.xyz * a.up.y;
	return normalize( dot( x, x ) > 0.01 ? x : y );
}

float HorizonDip( Atmosphere a )
{
	return atan( sqrt( max( a.up.w * ( a.up.w + 2.0 * a.size.x ), 0.0 ) ), a.size.x );
}

// The light as a photograph has it: more contrast, bright colours go over into white
vec3 FilmPlain( vec3 light )
{
	light = max( light, vec3( 0.0 ) );
	light = 0.33 * pow( mix( light, vec3( dot( light, vec3( 1.0 / 3.0 ) ) ), 0.1 ) / 0.27, vec3( 1.45 ) );
	light = 0.78 * ( 1.0 - exp( -light / 0.78 ) );
	light = ( light - 0.08 * dot( light, vec3( 1.0 / 3.0 ) ) ) / 0.92;
	return max( mix( vec3( dot( light, vec3( 0.2126, 0.7152, 0.0722 ) ) ), light, 1.22 ), vec3( 0.0 ) );
}

// And no green between a sunset's orange and the blue over it. GmxAirFilm in dx9.slang does the same
vec3 Film( vec3 light )
{
	const float earthly = target.w;
	light = FilmPlain( light );
	const float over = light.g - 0.46 * light.r - 0.54 * light.b, wide = 0.08 * max( light.r, max( light.g, light.b ) );
	light.g = max( light.g - earthly * 0.5 * ( over + sqrt( over * over + wide * wide ) ), 0.0 );
	return light;
}
