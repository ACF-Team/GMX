#version 460
#extension GL_GOOGLE_include_directive : require

// The sky: the air around the eye from its table, air further off gone through here, the stars' discs and the starry sky
// behind it all

#include "air.glsl"
#include "air_march.glsl"

layout( set = 0, binding = 8 ) uniform sampler2D sky;

layout( location = 0 ) in vec2 at;
layout( location = 0 ) out vec4 color;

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

float Noise( vec3 p )
{
	const vec3 i = floor( p ), f = p - i, w = f * f * ( 3.0 - 2.0 * f );
	float sum = 0.0;
	for ( int k = 0; k < 8; k++ )
	{
		const vec3 o = vec3( k & 1, ( k >> 1 ) & 1, k >> 2 ), s = mix( 1.0 - w, w, o );
		sum += Random01( uvec3( ivec3( i + o ) + 4096 ) ).x * s.x * s.y * s.z;
	}
	return sum;
}

// The band of the galaxy, 0 to 1
float Galaxy( vec3 way )
{
	const float over = dot( way, vec3( 0.0, 0.46, 0.888 ) );
	const float band = exp( -over * over * 28.0 );
	if ( band < 0.01 )
		return 0.0;
	const float clouds = Noise( way * 5.0 ) * 0.55 + Noise( way * 13.0 ) * 0.3 + Noise( way * 31.0 ) * 0.15;
	const float dark = Noise( way * 9.0 + 40.0 ) * 0.6 + Noise( way * 23.0 + 40.0 ) * 0.4;
	return band * smoothstep( 0.25, 0.8, clouds ) * ( 1.0 - 0.7 * exp( -over * over * 300.0 ) * smoothstep( 0.35, 0.6, dark ) );
}

vec3 Stars( vec3 way, float pixel )
{
	const vec3 size = abs( way );
	const int axis = size.x > size.y && size.x > size.z ? 0 : size.y > size.z ? 1 : 2;
	const float ahead = way[axis];
	const vec2 flat_ = vec2( way[( axis + 1 ) % 3], way[( axis + 2 ) % 3] ) / abs( ahead );
	const vec2 even = atan( flat_ ) * ( 4.0 / PI ) * 0.5 + 0.5;
	const uint side = uint( axis * 2 ) + ( ahead < 0.0 ? 1u : 0u );
	const float galaxy = Galaxy( way );
	vec3 sum = vec3( 0.011, 0.0115, 0.014 ) * galaxy;
	const float cells[3] = float[]( 22.0, 58.0, 150.0 ), chance[3] = float[]( 0.05, 0.12, 0.2 ), brightest[3] = float[]( -0.5, 3.0, 4.8 ), dimmest[3] = float[]( 3.5, 5.0, 6.8 );
	for ( int i = 0; i < 3; i++ )
	{
		const vec2 cell = min( floor( even * cells[i] ), cells[i] - 1.0 );
		const uvec3 seed = uvec3( cell, side * 3u + uint( i ) );
		const vec3 a = Random01( seed ), b = Random01( seed + uvec3( 0u, 0u, 64u ) );
		if ( a.z > chance[i] * ( 0.7 + 1.6 * galaxy ) )
			continue;
		const vec2 in_ = tan( ( ( cell + 0.2 + a.xy * 0.6 ) / cells[i] * 2.0 - 1.0 ) * ( PI / 4.0 ) );
		vec3 star;
		star[axis] = sign( ahead );
		star[( axis + 1 ) % 3] = in_.x;
		star[( axis + 2 ) % 3] = in_.y;
		star = normalize( star );
		// three times as many for each magnitude dimmer
		const float magnitude = dimmest[i] + log( max( b.x, 1e-4 ) ) / log( 3.0 );
		const float bright = 9.0 * pow( 10.0, -0.4 * max( magnitude, brightest[i] ) );
		const float wide = ( 0.5 + 0.3 * min( bright, 1.5 ) ) * pixel, away = length( way - star );
		const vec3 tint = mix( vec3( 1.0, 0.72, 0.5 ), vec3( 0.68, 0.8, 1.0 ), smoothstep( 0.05, 0.8, b.y ) );
		sum += mix( vec3( 1.0 ), tint, 0.7 ) * bright * exp( -away * away / ( 2.0 * wide * wide ) );
	}
	return sum;
}

// What a sun's half size is drawn as over what it is
const float DISC = 1.6;

void Disc( int s, vec3 way, inout vec3 sky_ )
{
	const vec3 star = StarWay( s, vec3( 0.0 ) );
	const float size = max( stars[s].light.w * DISC, ground.w * 0.75 ), off = length( way - star ), away = off / size;
	if ( off > 0.5 )
		return;
	const float all = max( max( stars[s].light.r, stars[s].light.g ), max( stars[s].light.b, 1e-12 ) );
	vec3 light = stars[s].light.rgb / all, glare = light;
	for ( int i = 0; i < count.x; i++ )
	{
		const Atmosphere a = airs[i];
		const Spot spot = SpotIn( a, way, 0.0 );
		light *= ToStar( a, spot, vec3( 0.0 ), way, way, 0.0, 1e-7 );
		glare *= ToStar( a, spot, vec3( 0.0 ), way, star, 0.0, stars[s].light.w );
	}
	// the glow in an eye or a lens, less of it from a low sun
	const float glares = max( glare.r, max( glare.g, glare.b ) ), near = max( off - size, 0.0 ) / max( stars[s].light.w, 0.00465 );
	if ( glares > 0.0 )
	{
		const float close = ( 0.6 * exp( -near / 2.2 ) + 0.3 * exp( -near / 8.0 ) ) * mix( 0.6, 1.0, smoothstep( 0.02, 0.6, glares ) );
		const float wide = 0.12 / ( 1.0 + near * near / 256.0 ) * max( 1.0 - off * 2.0, 0.0 );
		const vec3 glow = pow( glare / glares, vec3( 0.45 ) ) * ( ( close + wide ) * smoothstep( 0.0, 0.01, glares ) );
		sky_ += glow * max( 1.0 - sky_, vec3( 0.0 ) );
	}
	// far brighter than can be shown: white high up, and in the colour the air leaves it further down, darker to its edge
	const float most = max( light.r, max( light.g, light.b ) ), part = clamp( ( 1.0 - away ) * size / ground.w + 0.5, 0.0, 1.0 );
	if ( most > 1e-7 && part > 0.0 )
	{
		const float high = smoothstep( 0.1, 1.0, most ), in_ = sqrt( max( 1.0 - away * away, 0.0 ) );
		const vec3 shown = mix( pow( light / most, vec3( 0.18 ) ), vec3( 1.0 ), high ) * ( 1.0 - ( 1.0 - in_ ) * ( 1.0 - high ) * vec3( 0.0, 0.12, 0.3 ) );
		sky_ = mix( sky_, max( shown, sky_ ), part );
	}
}

// GmxAirFilm in dx9.slang
vec3 Film( vec3 light )
{
	const float earthly = target.w;
	light = max( light, vec3( 0.0 ) );
	light = 0.33 * pow( mix( light, vec3( dot( light, vec3( 1.0 / 3.0 ) ) ), 0.1 ) / 0.27, vec3( 1.45 ) );
	light = 0.78 * ( 1.0 - exp( -light / 0.78 ) );
	light = ( light - 0.08 * dot( light, vec3( 1.0 / 3.0 ) ) ) / 0.92;
	light = max( mix( vec3( dot( light, vec3( 0.2126, 0.7152, 0.0722 ) ) ), light, 1.22 ), vec3( 0.0 ) );
	const float over = light.g - 0.46 * light.r - 0.54 * light.b, wide = 0.08 * max( light.r, max( light.g, light.b ) );
	light.g = max( light.g - earthly * 0.5 * ( over + sqrt( over * over + wide * wide ) ), 0.0 );
	return light;
}

void main()
{
	const vec2 flat_ = ( at + middle.xy ) * vec2( view[0].w, view[1].w );
	const vec3 way = normalize( view[0].xyz * flat_.x + view[1].xyz * flat_.y + view[2].xyz );
	vec3 light = vec3( 0.0 ), through = vec3( 1.0 );
	if ( count.y > 0 )
	{
		const Atmosphere a = airs[0];
		const vec3 x = SkyAcross( a ), y = cross( a.up.xyz, x );
		const float dip = HorizonDip( a ), up = asin( clamp( dot( way, a.up.xyz ), -1.0, 1.0 ) ) + dip, half_ = float( textureSize( sky, 0 ).y / 2 );
		const float s = sqrt( up >= 0.0 ? up / ( PI * 0.5 + dip ) : -up / ( PI * 0.5 - dip ) ) * ( half_ - 1.0 );
		const float around = atan( dot( way, y ), dot( way, x ) ) / ( 2.0 * PI );
		vec4 kept = textureLod( sky, vec2( around, ( up >= 0.0 ? half_ - 0.5 - s : half_ + 0.5 + s ) / ( half_ * 2.0 ) ), 0.0 );
		// some of the other side in the pixels on the horizon
		const float on = 0.5 - abs( up ) / ground.w;
		if ( on > 0.0 )
			kept = mix( kept, textureLod( sky, vec2( around, ( up >= 0.0 ? half_ + 0.5 : half_ - 0.5 ) / ( half_ * 2.0 ) ), 0.0 ), on );
		light = kept.rgb;
		through = vec3( kept.a );
	}
	bool lands = count.y > 0 && through.g <= 0.0;
	// nearest first
	int done = 0;
	for ( int n = count.y; n < count.x; n++ )
	{
		int next = -1;
		float nearest = 1e30;
		for ( int i = count.y; i < count.x; i++ )
		{
			float from, to;
			bool grounded;
			if ( ( done & ( 1 << i ) ) == 0 && Span( airs[i], way, from, to, grounded ) && from < nearest )
			{
				nearest = from;
				next = i;
			}
		}
		if ( next < 0 || lands )
			break;
		done |= 1 << next;
		if ( Look( way, next, next + 1, ceil( volume.w * 0.4 ), light, through ) )
		{
			lands = true;
			through = vec3( 0.0 );
		}
	}
	light = Film( light );
	if ( !lands )
	{
		const float sky_ = dot( light, vec3( 0.3, 0.5, 0.2 ) ) / 0.012;
		vec3 behind = vec3( space[0].w, space[1].w, space[2].w ) + night.rgb * 0.03;
		if ( night.w > 0.0 && sky_ < 20.0 )
			behind += Stars( vec3( dot( space[0].xyz, way ), dot( space[1].xyz, way ), dot( space[2].xyz, way ) ), ground.w * pow( dot( way, view[2].xyz ), 1.5 ) ) * night.w / ( 1.0 + sky_ * sky_ );
		light += through * behind;
		for ( int s = 0; s < count.z; s++ )
			Disc( s, way, light );
	}
	light *= target.x;
	if ( target.y == 0.0 )
		light = pow( max( light, vec3( 0.0 ) ), vec3( 1.0 / 2.2 ) );
	// a step of the picture's own, in its own gamma
	const float grain = fract( 52.9829189 * fract( dot( gl_FragCoord.xy, vec2( 0.06711056, 0.00583715 ) ) ) ) - 0.5;
	const vec3 slope = target.y == 0.0 ? vec3( 1.0 ) : max( 2.2 * pow( max( light, vec3( 0.0 ) ), vec3( 0.545 ) ), vec3( 0.0774 ) );
	color = vec4( max( light + grain * target.z * slope, vec3( 0.0 ) ), 1.0 );
}
