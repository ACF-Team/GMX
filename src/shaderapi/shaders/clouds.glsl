// What's shared by the passes that draw clouds (vkclouds.cpp). After air.glsl and air_march.glsl, and in their lengths
// After A. Schneider, Nubis, 2017 to 2023, and S. Hillaire, Physically Based Sky, Atmosphere and Cloud Rendering in Frostbite, 2016

// how many clouds wide the shapes are
const float SHAPE_WIDE = 2.9;
const int CLOUDS = 4, SHADOW_SIZE = 256, SHADOWS = 3;

struct Cloud
{
	vec4 shell;			// its underside's height, how thick it is, its atmosphere, how much light a length of it takes
	vec4 look;			// how much of the sky it covers, flat to heaped, how much light it swallows, how torn it is
	vec4 color;
	vec4 rows[3];		// to its own space, turned by its wind on a planet
	vec4 places[5];		// where the eye is in the noises for where it is, twice, its shape, its edges and its systems, w how many go in a length
};

layout( std140, set = 0, binding = 6 ) uniform Clouds
{
	Cloud clouds[CLOUDS];
	vec4 past[3];		// from a place around the eye to the last picture's right, up and ahead, w how far the eye moved
	vec4 pastView;		// 1 over its half size one unit ahead, where its middle is across, and from where on clouds are far
	vec4 depths;		// from depth to how far ahead: a / ( depth - b ), then units to lengths, what counts as endlessly far
	ivec4 port;			// the view's corner and size in the depth buffer
	ivec4 sizes;		// what's traced, and what's kept
	ivec4 cloudCount;	// layers, which pixel of four and whose turn it is, the depth buffer's samples, 0 without a last picture, 1 when blocks take turns, 2 when every other does, 3 when none do
	vec4 quality;		// most steps, how much steps grow by, light steps, how far the picture's own noise goes on
	vec4 shadowAcross;	// the shadows' maps lie flat under the eye, along these two
	vec4 shadowUp;
	vec4 shadowMiddle[SHADOWS];
	vec4 shadowWide;	// half of each
	ivec4 cloudSlice;	// which of sixteen parts of the sky around is made
};

layout( set = 0, binding = 7 ) uniform sampler3D shapes;
layout( set = 0, binding = 8 ) uniform sampler3D edges;

// The way through a pixel of the kept picture
vec3 PixelWay( vec2 at )
{
	const vec2 flat_ = ( at / vec2( sizes.zw ) * vec2( 2.0, -2.0 ) + vec2( -1.0, 1.0 ) + middle.xy ) * vec2( view[0].w, view[1].w );
	return view[0].xyz * flat_.x + view[1].xyz * flat_.y + view[2].xyz;
}

#ifdef DEPTH
#ifdef SAMPLES
layout( set = 0, binding = 9 ) uniform sampler2DMS depth;
#else
layout( set = 0, binding = 9 ) uniform sampler2D depth;
#endif

// How far ahead there's something, in lengths
float SceneAhead( ivec2 pixel )
{
	const float d = texelFetch( depth, port.xy + clamp( pixel, ivec2( 0 ), port.zw - 1 ), 0 ).x - depths.y;
	const float ahead = abs( d ) > 1e-12 ? depths.x / d * depths.z : 1e30;
	return ahead > 0.0 && ahead < min( depths.w, 1e29 ) ? ahead : 1e30;
}

// Whether what's behind two places is as far, for both to have the same clouds in front
bool Alike( float a, float b, float cloud )
{
	return min( a, b ) > cloud * 1.02 || abs( a - b ) < 0.1 * min( a, b );
}

// Where in the last picture a place was that's away off, 0 to 1, or -1 for nowhere
vec2 Before( vec2 at, float away )
{
	const vec3 p = PixelWay( at ) * min( away, 1e6 );
	const vec3 then = vec3( dot( past[0].xyz, p ) + past[0].w, dot( past[1].xyz, p ) + past[1].w, dot( past[2].xyz, p ) + past[2].w );
	if ( then.z <= 0.0 )
		return vec2( -1.0 );
	const vec2 flat_ = then.xy / then.z * pastView.xy - vec2( pastView.z, 0.0 ), uv = vec2( flat_.x, -flat_.y ) * 0.5 + 0.5;
	return all( greaterThan( uv, vec2( 0.0 ) ) ) && all( lessThan( uv, vec2( 1.0 ) ) ) ? uv : vec2( -1.0 );
}
#endif

// The noises for where clouds are don't lie the same way, or their repeating would show
vec3 Askew( vec3 p )
{
	return vec3( 0.8 * p.x - 0.6 * p.y, 0.6 * p.x + 0.8 * p.y, p.z );
}

vec3 AskewMore( vec3 p )
{
	return vec3( 0.28 * p.x + 0.96 * p.y, -0.96 * p.x + 0.28 * p.y, p.z );
}

float Remap( float x, float from, float to )
{
	return clamp( ( x - from ) / max( to - from, 1e-4 ), 0.0, 1.0 );
}

// A place around the eye
struct Place
{
	float h;
	vec3 up;
	float part;
};

Place PlaceIn( Atmosphere a, vec3 p )
{
	Place at;
	const float r = a.size.x + a.up.w, more = 2.0 * r * dot( a.up.xyz, p ) + dot( p, p );
	at.h = a.up.w + more / ( r + sqrt( max( r * r + more, 0.0 ) ) );
	at.up = ( a.up.xyz * r + p ) / max( a.size.x + at.h, 1e-6 );
	at.part = 1.0;
	const int shape = int( a.size.z );
	if ( shape == BOX || shape == ISLAND )
	{
		const vec3 its = vec3( dot( a.rows[0].xyz, p ) + a.rows[0].w, dot( a.rows[1].xyz, p ) + a.rows[1].w, dot( a.rows[2].xyz, p ) + a.rows[2].w );
		at.part = shape == ISLAND ? SidePart( length( its.xy ), a.extents.x, min( a.extents.w, a.extents.x ) ) :
			SidePart( abs( its.x ), a.extents.x, min( a.extents.w, a.extents.x ) ) * SidePart( abs( its.y ), a.extents.y, min( a.extents.w, a.extents.y ) );
	}
	return at;
}

vec3 Turned( Cloud c, vec3 p )
{
	return vec3( dot( c.rows[0].xyz, p ), dot( c.rows[1].xyz, p ), dot( c.rows[2].xyz, p ) );
}

// Where on the ground a place is over, in the clouds' own space
vec3 LowIn( Cloud c, Atmosphere a, vec3 p, Place at )
{
	const vec3 its = Turned( c, p );
	return int( a.size.z ) == PLANET ? its - Turned( c, at.up ) * ( at.h - c.shell.x ) : vec3( its.xy, 0.0 );
}

// Clouds come in systems far wider than they are, with clearer sky in between: how much of the sky they cover there
float CoverNear( Cloud c, Atmosphere a, vec3 p )
{
	const float vary = 1.0 - abs( 2.0 * c.look.x - 1.0 );
	const vec3 low = AskewMore( LowIn( c, a, p, PlaceIn( a, p ) ) ) * c.places[4].w;
	// drawn out and bent by a slower one
	const float bend = textureLod( shapes, c.places[4].xyz * 0.37 + low * 0.37, 0.0 ).b - 0.5;
	const vec4 noise = textureLod( shapes, c.places[4].xyz + low + vec3( bend, -bend, bend ) * 0.35, 0.0 );
	return clamp( c.look.x + ( ( noise.a - 0.5 ) * 2.6 + ( noise.b - 0.5 ) * 0.9 ) * vary, 0.0, 1.0 );
}

// How blurred a noise is to be read a length apart
float Blur( float apart, float often )
{
	return log2( max( apart * often * 128.0, 1.0 ) );
}

// A place's shape from the noises there
float Shaped( Cloud c, Place at, float high, vec2 near_, vec2 wide, vec3 noise )
{
	const float vary = 1.0 - abs( 2.0 * c.look.x - 1.0 );
	const float many = c.look.x + ( ( near_.x * 0.55 + wide.x * 0.45 - 0.5 ) * 3.4 - 0.3 ) * vary;
	// small ones among the large
	const float cover = clamp( many + ( noise.z - 0.5 ) * 1.3 * vary, 0.0, 1.0 ) * at.part;
	const float top = mix( 0.3, 1.0, c.look.y ) * mix( 0.12, 1.0, cover * cover ) * clamp( 0.85 + ( near_.y + wide.y - 1.0 ) * 1.6, 0.35, 1.0 );
	// level under it, and narrower going up
	const float up = high / top;
	const float profile = smoothstep( 0.0, 0.035, high ) * ( 1.0 - mix( smoothstep( 0.6, 1.0, up ), up * up * ( 1.3 - 0.3 * up ), c.look.y ) );
	const float lumps = mix( noise.x, noise.y, 0.4 );
	const float shape = clamp( ( cover * 1.15 + ( lumps - 0.62 ) * 0.9 - ( 1.0 - profile ) ) / 0.6, 0.0, 1.0 );
	return cover > 0.01 && high > 0.0 && high < min( top, 1.0 ) ? shape : 0.0;
}

// How thick it is there without its lumps and torn edges, 0 to 1, or under 0 for how far it is from any cloud. high is 0 at
// its underside, 1 at its top
float ShapeAt( Cloud c, Atmosphere a, vec3 p, float apart, out float high )
{
	const Place at = PlaceIn( a, p );
	high = ( at.h - c.shell.x ) / c.shell.y;
	if ( high <= 0.0 || high >= 1.0 || at.part <= 0.0 )
		return 0.0;
	// where there are any goes by the ground under it
	const vec3 low = LowIn( c, a, p, at );
	const vec2 near_ = textureLod( shapes, c.places[0].xyz + low * c.places[0].w, Blur( apart, c.places[0].w ) ).ba, wide = textureLod( shapes, c.places[1].xyz + Askew( low ) * c.places[1].w, Blur( apart, c.places[1].w ) ).ba;
	const float vary = 1.0 - abs( 2.0 * c.look.x - 1.0 );
	const float many = c.look.x + ( ( near_.x * 0.55 + wide.x * 0.45 - 0.5 ) * 3.4 - 0.3 ) * vary;
	if ( many <= -0.3 * vary )
		return many + 0.3 * vary;
	return Shaped( c, at, high, near_, wide, textureLod( shapes, c.places[2].xyz + Turned( c, p ) * c.places[2].w, Blur( apart, c.places[2].w ) ).rgb );
}

float Heaped( Cloud c, float high )
{
	return clamp( high * 9.0, 0.25, 1.0 ) * clamp( c.look.y * 2.0, 0.0, 1.0 );
}

// How much is left of a shape with lumps cut into it
float Left( Cloud c, float cut, float shape, float heaped )
{
	const float solid = shape - cut * c.look.w * mix( 1.7, 1.1, shape );
	return smoothstep( 0.0, mix( 0.55, 0.16, heaped * shape ), solid ) * mix( 0.25, 1.0, shape );
}

float TornBy( Cloud c, vec4 noise, float shape, float high )
{
	const float heaped = Heaped( c, high );
	return Left( c, mix( 1.0 - noise.r * 0.65 - noise.g * 0.35, noise.b * 0.62 + noise.a * 0.38, heaped ), shape, heaped );
}

// The same with its lumps, small ones on large ones, and torn low down and where there's little
float DensityAt( Cloud c, Atmosphere a, vec3 p, float shape, float high, float near, float lod )
{
	const vec3 at = c.places[3].xyz + Turned( c, p ) * c.places[3].w;
	const vec4 noise = textureLod( edges, at, lod );
	const float heaped = Heaped( c, high );
	float cut = mix( 1.0 - noise.r * 0.65 - noise.g * 0.35, noise.b * 0.62 + noise.a * 0.38, heaped );
	if ( near > 0.0 )
	{
		// smaller ones from the same
		const vec4 fine = textureLod( edges, at.zxy * 3.7, max( lod + 1.9, 0.0 ) );
		cut += mix( 0.5 - fine.g, fine.b * 0.6 + fine.a * 0.4 - 0.5, heaped ) * 0.75 * min( near, 1.0 );
		if ( near > 1.2 )
		{
			const vec4 finest = textureLod( edges, at.yzx * 14.3, max( lod + 3.8, 0.0 ) );
			cut += mix( 0.5 - finest.g, finest.b * 0.6 + finest.a * 0.4 - 0.5, heaped ) * 0.4 * min( ( near - 1.2 ) * 5.0, 1.0 );
		}
	}
	return Left( c, cut, shape, heaped );
}

#ifdef SHADOWED
layout( set = 0, binding = 12 ) uniform sampler2D shadows;

// How much of the first star's light the clouds take from a place at their underside's height
float ShadowAt( vec3 q )
{
	const vec2 flat_ = vec2( dot( shadowAcross.xyz, q ), dot( shadowUp.xyz, q ) );
	float taken = 0.0, left = 1.0;
	for ( int i = 0; i < SHADOWS && left > 0.0; i++ )
	{
		const vec2 there = ( flat_ - shadowMiddle[i].xy ) / shadowWide[i];
		const float share = left * ( 1.0 - smoothstep( 0.8, 0.97, max( abs( there.x ), abs( there.y ) ) ) );
		if ( share <= 0.0 )
			continue;
		const vec2 uv = there * 0.5 + 0.5;
		taken += share * textureLod( shadows, vec2( uv.x, ( uv.y + float( i ) ) / float( SHADOWS ) ), 0.0 ).r;
		left -= share;
	}
	return taken;
}
#endif
