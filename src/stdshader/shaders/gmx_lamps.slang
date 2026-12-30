// The street lamps' light, from a map of it seen from above that gmx_shaderapi draws (vklamps.cpp): squares round the eye, each
// twice as wide as the one before. Positions are in the frame the engine draws in

#ifndef GMX_LAMPS_SLANG
#define GMX_LAMPS_SLANG

// 1 where the map has lamps
[vk::constant_id( 102 )] const int GMX_LAMPS = 0;

// vkdxso.h's GmxLamps_t, in a set of GMX's own
[[vk::binding( 0, 1 )]] cbuffer GmxLamps
{
	float4 gmx_lampSquares[9];		// xy where the frame's middle is on the square, z 1 / how wide it is, w how wide the first is over that
	float4 gmx_lampMiddle;			// xy what they're round, z the frame's height over the map's middle, w how wide a pixel is one unit ahead, in
									// the first one's texels
	int4 gmx_lampFirst;				// x the finest square that's up to date
};
// The squares from GMX_LAMP_NEAR on are for what's far off: rgb the light on what faces up, w where the lamps' heads are. The
// others have rgb the light without how it falls to the side, w how far to the side it comes from over how high the lamp is, squared
[[vk::binding( 1, 1 )]] Sampler2DArray gmx_lampLight;
// How much of it walls get that face along x, against it, along y and against it
[[vk::binding( 2, 1 )]] Sampler2DArray gmx_lampFrom;
// x where the lamps' feet are, y 1 / how high they are
[[vk::binding( 3, 1 )]] Sampler2DArray gmx_lampHigh;

#define GMX_LAMP_SQUARES 9
#define GMX_LAMP_NEAR 3
// How far from the first one's middle the next one has taken over, in units: 205 of its texels
#define GMX_LAMP_REACH 13120.0

// ahead: how far it is from the eye along the view
float3 GmxLampLight( float3 position, float3 normal, float ahead, float2 pixel )
{
	// the nearest square that reaches here with texels no smaller than the pixel
	float2 away = abs( position.xy - gmx_lampMiddle.xy );
	float far = max( max( away.x, away.y ) * ( 1.0 / GMX_LAMP_REACH ), ahead * gmx_lampMiddle.w );
	// 0 up to 1, 1 up to 2, 2 up to 4 and so on, from its exponent
	int square = clamp( ( asint( far ) >> 23 ) - 126, gmx_lampFirst.x, GMX_LAMP_SQUARES - 1 );
	// towards the end of what it's for more and more pixels take the next one
	float next = far * gmx_lampSquares[square].w - 0.825;
	if ( next > 0.0 && next > 0.175 * frac( 52.9829189 * frac( dot( pixel, float2( 0.06711056, 0.00583715 ) ) ) ) )
	{
		if ( ++square >= GMX_LAMP_SQUARES )
			return float3( 0.0, 0.0, 0.0 );
	}

	float3 at = float3( position.xy * gmx_lampSquares[square].z + gmx_lampSquares[square].xy, float( square ) );
	float high = position.z + gmx_lampMiddle.z;
	float4 light = gmx_lampLight.SampleLevel( at, 0.0 );
	// walls get what they do on average, and nothing's lit from much higher than the lamps
	if ( square >= GMX_LAMP_NEAR )
		return light.rgb * ( saturate( ( light.w - high ) * ( 1.0 / 200.0 ) ) * ( 0.46 + 0.54 * saturate( normal.z ) ) );
	float2 lamp = gmx_lampHigh.SampleLevel( at, 0.0 ).xy;
	// how far under the lamps' heads, 1 at their feet: from nearer they're further to the side. Well under their feet there's a
	// bridge or the ground in between
	float under = 1.0 - ( high - lamp.x ) * lamp.y, near = max( under, 0.65 );
	float falls = 1.0 / ( near * near + light.w );
	falls = min( falls, 8.0 * near * near * falls * falls ) * saturate( min( under * 8.0, 4.0 - 2.5 * under ) );
	light.rgb *= falls;
	// a tenth comes back up from the ground
	float facing = max( normal.z, 0.1 );
	if ( dot( normal.xy, normal.xy ) > 1e-4 )
	{
		// a wall right beside a lamp would go white, whatever lights it
		float wall = dot( gmx_lampFrom.SampleLevel( at, 0.0 ), max( float4( normal.x, -normal.x, normal.y, -normal.y ), 0.0 ) ) / near;
		facing += wall / ( 1.0 + 0.4 * wall * light.g );
	}
	return light.rgb * facing;
}

#endif // GMX_LAMPS_SLANG
