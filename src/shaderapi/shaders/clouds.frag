#version 460
#extension GL_GOOGLE_include_directive : require

// The clouds' picture over what's drawn

#include "air.glsl"
#include "air_march.glsl"
#define DEPTH
#include "clouds.glsl"

layout( set = 0, binding = 14 ) uniform sampler2D kept;
layout( set = 0, binding = 15 ) uniform sampler2D keptAway;

layout( location = 0 ) in vec2 at;
layout( location = 0 ) out vec4 color;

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
	if ( color.a > 0.999 )
		discard;
	color.rgb *= target.x;
	const float grain = fract( 52.9829189 * fract( dot( gl_FragCoord.xy, vec2( 0.06711056, 0.00583715 ) ) ) ) - 0.5;
	color.rgb = max( color.rgb + grain * target.z * ( 1.0 - color.a ) * max( 2.2 * pow( max( color.rgb, vec3( 0.0 ) ), vec3( 0.545 ) ), vec3( 0.0774 ) ), vec3( 0.0 ) );
}
