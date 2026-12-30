// The street lamps' light, from a map of it seen from above that gmx_shaderapi draws (vklamps.cpp): squares round the eye, each
// four times as wide as the one before. Positions are in the frame the engine draws in

#ifndef GMX_LAMPS_SLANG
#define GMX_LAMPS_SLANG

// 1 where the map has lamps
[vk::constant_id( 102 )] const int GMX_LAMPS = 0;

// vkdxso.h's GmxLamps_t, in a set of GMX's own
[[vk::binding( 0, 1 )]] cbuffer GmxLamps
{
	float4 gmx_lampSquares[5];		// xy where the frame's middle is on the square, z 1 / how wide it is
	float4 gmx_lampMiddle;			// xy what they're round, z the frame's height over the map's middle, w how many squares
};
[[vk::binding( 1, 1 )]] Sampler2DArray gmx_lampLight;
[[vk::binding( 2, 1 )]] Sampler2DArray gmx_lampFrom;

// lamps.frag's, t is how far to the side the lamp is over how high it is, squared
float GmxLampFalls( float t )
{
	return min( 1.0 + t, 8.0 ) / ( ( 1.0 + t ) * ( 1.0 + t ) );
}

// Light on a surface at one place of a square
float3 GmxLampLightOn( int square, float3 position, float3 normal )
{
	float3 at = float3( position.xy * gmx_lampSquares[square].z + gmx_lampSquares[square].xy, float( square ) );
	float4 light = gmx_lampLight.SampleLevel( at, 0.0 );
	float bright = dot( light.rgb, float3( 0.2126, 0.7152, 0.0722 ) );
	if ( bright < 1e-5 )
		return float3( 0.0, 0.0, 0.0 );
	float4 from = gmx_lampFrom.SampleLevel( at, 0.0 ) / bright;
	// it was worked out for the lamps' feet: nearer to their height they're further to the side and closer. What's well under
	// them has a bridge or the ground in between
	float high = light.a / bright * 64.0, over = ( position.z + gmx_lampMiddle.z - from.z * 64.0 ) / high;
	if ( over >= 1.0 )
		return float3( 0.0, 0.0, 0.0 );
	float nearer = 1.0 / max( 1.0 - over, 0.05 ), t = from.w * from.w;
	float there = GmxLampFalls( t * nearer * nearer ) / GmxLampFalls( t ) * nearer * nearer * smoothstep( -0.6, -0.2, over ) * saturate( ( 1.0 - over ) * 8.0 );
	float aside = max( dot( normal.xy, from.xy ), 0.0 ) + max( from.w - length( from.xy ), 0.0 ) * length( normal.xy ) * 0.318;
	// what's right beside a lamp isn't blinding
	return light.rgb * min( ( max( normal.z, 0.0 ) + aside * nearer ) * there, 2.0 );
}

float3 GmxLampLight( float3 position, float3 normal )
{
	if ( GMX_LAMPS == 0 )
		return float3( 0.0, 0.0, 0.0 );
	float length2 = dot( normal, normal );
	normal = length2 > 1e-6 ? normal * rsqrt( length2 ) : float3( 0.0, 0.0, 1.0 );
	float2 away = abs( position.xy - gmx_lampMiddle.xy );
	float far = max( away.x, away.y );
	for ( int square = 0; square < int( gmx_lampMiddle.w ); square++ )
	{
		// towards its edge the next one takes over
		float next = smoothstep( 0.33, 0.40, far * gmx_lampSquares[square].z );
		if ( next >= 1.0 )
			continue;
		float3 light = GmxLampLightOn( square, position, normal ) * ( 1.0 - next );
		if ( next > 0.0 && square + 1 < int( gmx_lampMiddle.w ) )
			light += GmxLampLightOn( square + 1, position, normal ) * next;
		return light;
	}
	return float3( 0.0, 0.0, 0.0 );
}

#endif // GMX_LAMPS_SLANG
