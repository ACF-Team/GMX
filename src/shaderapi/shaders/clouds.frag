#version 460
#extension GL_GOOGLE_include_directive : require

// The clouds' picture over what's drawn

#include "air.glsl"
#include "air_march.glsl"
#define DEPTH
#define SHADOWED
#include "clouds.glsl"

layout( set = 0, binding = 4 ) uniform sampler3D lights;
layout( set = 0, binding = 5 ) uniform sampler3D lefts;
layout( set = 0, binding = 14 ) uniform sampler2D kept;
layout( set = 0, binding = 15 ) uniform sampler2D keptAway;

layout( location = 0 ) in vec2 at;
layout( location = 0 ) out vec4 color;

// What the clouds leave of the light on something that's drawn
float Shaded( vec3 along, float ahead )
{
	const vec3 p = along * ahead, star = StarWay( 0, p );
	const Cloud c = clouds[0];
	const Atmosphere a = airs[0];
	const Place its = PlaceIn( a, p );
	const float mu = dot( its.up, star ), over = its.h - c.shell.x;
	if ( int( c.shell.z ) != 0 || count.z == 0 || over >= c.shell.y || mu <= 0.0 )
		return 1.0;
	float through = 1.0 - ShadowAt( p - star * ( over / max( mu, 0.1 ) ) );
	through = mix( through, 1.0, clamp( over / c.shell.y, 0.0, 1.0 ) );
	// the sky still lights it
	const float sun = dot( ThroughAt( its.h, mu, a.size.x, a.size.y, a.size.w ), vec3( 0.3, 0.6, 0.1 ) ) * mu, sky = dot( SkylightAt( its.h, mu, a.size.y, a.size.w ), vec3( 0.3, 0.6, 0.1 ) );
	const float dark = ( 1.0 - through ) * 0.9 * sun / max( sun + sky, 1e-9 );
	// and the haze in front of it isn't darker
	const vec3 size = vec3( textureSize( lights, 0 ) );
	const vec2 reach = Reach( normalize( along ) );
	const float t = length( along ) * ahead, z = sqrt( clamp( ( t - reach.x ) / reach.y, 0.0, 1.0 ) ) * ( size.z - 1.0 );
	const vec3 place = ( vec3( ( vec2( at.x, -at.y ) * 0.5 + 0.5 ) * ( size.xy - 1.0 ), z ) + 0.5 ) / size;
	const float left = textureLod( lefts, place, 0.0 ).g * 0.25, light = textureLod( lights, place, 0.0 ).g;
	return 1.0 - dark * left / max( left + light, 1e-6 );
}

void main()
{
	const vec2 uv = vec2( at.x, -at.y ) * 0.5 + 0.5, p = uv * vec2( sizes.zw ) - 0.5;
	const ivec2 pixel = ivec2( gl_FragCoord.xy ) - port.xy, base = ivec2( floor( p ) );
	const vec2 f = p - vec2( base );
	const float ahead = SceneAhead( pixel );
	vec4 sum = vec4( 0.0 );
	float all = 0.0, nearest = 1e30;
	vec4 alike = vec4( 0.0, 0.0, 0.0, 1.0 );
	for ( int i = 0; i < 4; i++ )
	{
		const ivec2 o = ivec2( i & 1, i >> 1 ), q = clamp( base + o, ivec2( 0 ), sizes.zw - 1 );
		const vec2 away = texelFetch( keptAway, q, 0 ).xy;
		const vec4 c = texelFetch( kept, q, 0 );
		const float apart = min( away.y, ahead ) > away.x * 1.02 ? 0.0 : abs( away.y - ahead ) / min( away.y, ahead );
		const float w = mix( 1.0 - f.x, f.x, float( o.x ) ) * mix( 1.0 - f.y, f.y, float( o.y ) ) * ( apart < 0.1 ? 1.0 : 0.0 );
		sum += c * w;
		all += w;
		if ( apart < nearest )
		{
			nearest = apart;
			alike = c;
		}
	}
	color = all > 0.01 ? sum / all : alike;
	const float share = color.a;
	if ( ahead < 1e29 )
		color.a *= Shaded( PixelWay( uv * vec2( sizes.zw ) ), ahead );
	if ( color.a > 0.999 )
		discard;
	color.rgb *= target.x;
	const float grain = fract( 52.9829189 * fract( dot( gl_FragCoord.xy, vec2( 0.06711056, 0.00583715 ) ) ) ) - 0.5;
	color.rgb = max( color.rgb + grain * target.z * ( 1.0 - share ) * max( 2.2 * pow( max( color.rgb, vec3( 0.0 ) ), vec3( 0.545 ) ), vec3( 0.0774 ) ), vec3( 0.0 ) );
}
