// What's shared by the passes that draw atmospheres (vkair.cpp).
// After S. Hillaire, A Scalable and Production Ready Sky and Atmosphere Rendering Technique, 2020, and its sample code:
//
// MIT License
//
// Copyright (c) 2020 Epic Games, Inc.
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.

const float PI = 3.14159265;
const int AIRS = 4, STARS = 4;
const int FLAT = 0, BOX = 1, ISLAND = 2, PLANET = 3;
const float HEIGHTS = 256.0;
// How far around the horizon a star goes out, half of it in radians. Its own size is gone in a moment
const float SETTING = 0.022;
const vec2 THROUGH_SIZE = vec2( 256.0, 64.0 ), AGAIN_SIZE = vec2( 64.0, 32.0 );

// lengths are in hundredths of the first atmosphere's height, places are from the eye
struct Atmosphere
{
	vec4 up;			// at the eye, w how high that is
	vec4 size;			// the ground's radius, the air's height, its shape, its tables' layer
	vec4 rows[3];		// to its own space, w where the eye is in it
	vec4 extents;		// w how far inside its sides it fades out.
};

struct Star
{
	vec4 way;			// to it, w 1 for one with a place
	vec4 light;			// w half its size in radians
};

layout( std140, set = 0, binding = 0 ) uniform Air
{
	Atmosphere airs[AIRS];
	Star stars[STARS];
	vec4 view[3];		// right, up and ahead, w the picture's half size one unit ahead
	vec4 middle;		// xy where ahead is in the picture, z how wide a pixel of the clouds' is one unit ahead
	vec4 volume;		// where it starts, how far it goes, its steps, the sky's steps. Or Reach's, how far at most, and under 0 how far at least
	vec4 night;			// the light there's always, w how bright the stars are
	vec4 space[3];		// turns the stars, w what's behind them
	vec4 ground;		// what the ground gives back, w a pixel's size in radians
	vec4 target;		// what colours are multiplied by, 1 for linear ones, how far they're dithered
	ivec4 count;		// atmospheres, how many of those the eye's in, stars, 1 when gmx_view_distance ends the view
};

// three layers each: scattered by gas, scattered by haze and how far ahead, all that's lost and how much further ahead blue goes
layout( set = 0, binding = 1 ) uniform sampler2DArray heights;
layout( set = 0, binding = 2 ) uniform sampler2DArray throughs;
// light scattered more than once, then the sky's on the ground
layout( set = 0, binding = 3 ) uniform sampler2DArray agains;

struct Medium
{
	vec3 gas, haze, lost;
	float forward, blue;
};

Medium MediumAt( float h, float top, float layer )
{
	const float u = ( sqrt( clamp( h / top, 0.0, 1.0 ) ) * ( HEIGHTS - 1.0 ) + 0.5 ) / HEIGHTS;
	const vec4 haze = textureLod( heights, vec3( u, 0.5, layer * 3.0 + 1.0 ), 0.0 );
	const vec4 lost = textureLod( heights, vec3( u, 0.5, layer * 3.0 + 2.0 ), 0.0 );
	return Medium( textureLod( heights, vec3( u, 0.5, layer * 3.0 ), 0.0 ).rgb, haze.rgb, lost.rgb, haze.a, lost.a );
}

// How high it is after t from h, going up by mu. r is the radius at h
float Climb( float r, float h, float mu, float t )
{
	const float more = ( 2.0 * r * mu + t ) * t;
	return h + more / ( r + sqrt( max( r * r + more, 0.0 ) ) );
}

// Where a ray meets the sphere that's over above h. False when it doesn't
bool Sphere( float r, float mu, float radius, float h, float over, out float near, out float far )
{
	const float b = r * mu, c = ( h - over ) * ( h + over + 2.0 * radius ), d = b * b - c;
	near = far = 0.0;
	if ( d < 0.0 )
		return false;
	const float q = b > 0.0 ? -b - sqrt( d ) : -b + sqrt( d );
	const float other = q != 0.0 ? c / q : 0.0;
	near = min( q, other );
	far = max( q, other );
	return true;
}

float HorizonAt( float radius, float h )
{
	return -sqrt( max( h * ( h + 2.0 * radius ), 0.0 ) ) / ( radius + h );
}

// The share of light that comes through all the air above h from a way up by mu, as if there's no ground
vec3 ThroughAt( float h, float mu, float radius, float top, float layer )
{
	h = clamp( h, 0.0, top );
	const float r = radius + h, rho = sqrt( h * ( h + 2.0 * radius ) ), H = sqrt( top * ( top + 2.0 * radius ) );
	mu = max( mu, -rho / r );
	const float d = max( 0.0, -r * mu + sqrt( max( r * r * mu * mu + ( top - h ) * ( top + h + 2.0 * radius ), 0.0 ) ) );
	const float least = top - h, most = rho + H;
	const vec2 at = vec2( ( d - least ) / ( most - least ), rho / H );
	return textureLod( throughs, vec3( ( at * ( THROUGH_SIZE - 1.0 ) + 0.5 ) / THROUGH_SIZE, layer ), 0.0 ).rgb;
}

vec2 AgainPlace( float h, float mu, float top )
{
	const vec2 at = vec2( 0.5 + 0.5 * sign( mu ) * sqrt( abs( mu ) ), sqrt( clamp( h / top, 0.0, 1.0 ) ) );
	return ( at * ( AGAIN_SIZE - 1.0 ) + 0.5 ) / AGAIN_SIZE;
}

// What's scattered again and again at h, over the star's light. Kept as logarithms, dusk goes over many powers of ten
vec3 AgainAt( float h, float mu, float top, float layer )
{
	return exp( textureLod( agains, vec3( AgainPlace( h, mu, top ), layer ), 0.0 ).rgb );
}

// The sky's light on something facing up at h, over the star's
vec3 SkylightAt( float h, float mu, float top, float layer )
{
	return exp( textureLod( agains, vec3( AgainPlace( h, mu, top ), layer + float( AIRS ) ), 0.0 ).rgb );
}

float GasPhase( float c )
{
	return 3.0 / ( 16.0 * PI ) * ( 1.0 + c * c );
}

// Cornette and Shanks
vec3 HazePhase( float c, float forward, float blue )
{
	const vec3 g = clamp( forward + blue * vec3( -0.5, 0.0, 0.5 ), -0.98, 0.98 );
	const vec3 k = 3.0 / ( 8.0 * PI ) * ( 1.0 - g * g ) / ( 2.0 + g * g ), d = max( 1.0 + g * g - 2.0 * g * c, vec3( 1e-4 ) );
	return k * ( 1.0 + c * c ) / ( d * sqrt( d ) );
}

// Where step i of n starts between from and to: closer together near low
float StepAt( float i, float n, float from, float to, float low )
{
	const float a = sqrt( max( low - from, 0.0 ) ), b = sqrt( max( to - low, 0.0 ) );
	const float s = i / n * ( a + b ) - a;
	return clamp( low + s * abs( s ), from, to );
}
