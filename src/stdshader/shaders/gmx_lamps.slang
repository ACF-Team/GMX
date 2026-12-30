// The street lamps' light and the windows', from a map of it seen from above that gmx_shaderapi draws (vklamps.cpp): squares round
// the eye, each twice as wide as the one before. Positions are in the frame the engine draws in

#ifndef GMX_LAMPS_SLANG
#define GMX_LAMPS_SLANG

// 1 where the map has lamps, 2 for a street
[vk::constant_id( 102 )] const int GMX_LAMPS = 0;

// vkdxso.h's GmxLamps_t, in a set of GMX's own
[[vk::binding( 0, 1 )]] cbuffer GmxLamps
{
	float4 gmx_lampSquares[9];		// xy where the frame's middle is on the square, z 1 / how wide it is, w how wide the first is over that
	float4 gmx_lampMiddle;			// xy what they're round, z the frame's height over the map's middle, w how wide a pixel is one unit ahead, in
									// the first one's texels
	int4 gmx_lampFirst;				// x the finest square that's up to date, y 1 while street lamps are lit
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

// The finest square that reaches here with texels no smaller than the pixel. next: over 0 where the next one's taking over, 1 where
// it has. ahead: how far it is from the eye along the view
int GmxLampSquare( float3 position, float ahead, out float next )
{
	float2 away = abs( position.xy - gmx_lampMiddle.xy );
	float far = max( max( away.x, away.y ) * ( 1.0 / GMX_LAMP_REACH ), ahead * gmx_lampMiddle.w );
	// 0 up to 1, 1 up to 2, 2 up to 4 and so on, from its exponent
	int square = clamp( ( asint( far ) >> 23 ) - 126, gmx_lampFirst.x, GMX_LAMP_SQUARES - 1 );
	next = far * gmx_lampSquares[square].w * ( 1.0 / 0.3 ) - 0.7 / 0.3;
	return square;
}

float3 GmxLampLightOn( int square, float3 position, float3 normal )
{
	if ( square >= GMX_LAMP_SQUARES )
		return float3( 0.0, 0.0, 0.0 );
	float3 at = float3( position.xy * gmx_lampSquares[square].z + gmx_lampSquares[square].xy, float( square ) );
	float high = position.z + gmx_lampMiddle.z;
	float4 light = gmx_lampLight.SampleLevel( at, 0.0 );
	// the wider the texels are the more of a street's light is on what's beside it. Most of it is on the street, which is about a
	// fifth of the ground
	float wide = saturate( float( square ) * 0.2 ) * float( gmx_lampFirst.y );
	float share = GMX_LAMPS == 2 ? 1.0 + 6.0 * wide * wide : 1.0 - 0.68 * wide;
	// a pale one beside many lamps would go white
	if ( GMX_LAMPS == 2 )
		share /= 1.0 + 0.25 * light.g * ( share - 1.0 );
	light.rgb *= share;
	// walls get what they do on average, and nothing's lit from much higher than the lamps
	if ( square >= GMX_LAMP_NEAR )
		return light.rgb * ( saturate( ( light.w - high ) * ( 1.0 / 200.0 ) ) * ( 0.46 + 0.54 * saturate( normal.z ) ) );
	float2 lamp = gmx_lampHigh.SampleLevel( at, 0.0 ).xy;
	// how far under the lamps' heads, 1 at their feet: from nearer they're further to the side. Well under their feet there's a
	// bridge or the ground in between
	float under = 1.0 - ( high - lamp.x ) * lamp.y, near = max( under, 0.65 );
	float falls = 1.0 / ( near * near + light.w );
	falls = min( falls, 8.0 * near * near * falls * falls ) * saturate( min( under * 2.5, 4.0 - 2.5 * under ) );
	light.rgb *= falls;
	// a tenth comes back up from the ground, which isn't over it
	float facing = max( normal.z, 0.1 * saturate( ( high - lamp.x ) * ( 1.0 / 32.0 ) + 1.0 ) );
	if ( dot( normal.xy, normal.xy ) > 1e-4 )
	{
		// a wall right beside a lamp would go white, whatever lights it
		float wall = dot( gmx_lampFrom.SampleLevel( at, 0.0 ), max( float4( normal.x, -normal.x, normal.y, -normal.y ), 0.0 ) ) / near;
		facing += wall / ( 1.0 + 0.4 * wall * light.g );
	}
	return light.rgb * facing;
}

float3 GmxLampLight( float3 position, float3 normal, float ahead )
{
	float next;
	int square = GmxLampSquare( position, ahead, next );
	float3 light = GmxLampLightOn( square, position, normal );
	if ( next > 0.0 )
		light = lerp( light, GmxLampLightOn( square + 1, position, normal ), saturate( next ) );
	return light;
}

// On models, whose light parts would go white where the ground doesn't
float3 GmxLampModelLight( float3 light )
{
	return light / ( 1.0 + 0.4 * max( light.r, max( light.g, light.b ) ) );
}

float3 GmxLampModelLight( float3 position, float3 normal, float ahead )
{
	return GmxLampModelLight( GmxLampLight( position, normal, ahead ) );
}

// For a model's vertex
float3 GmxLampVertexLight( float3 position, float3 normal, float ahead )
{
	if ( GMX_LAMPS == 0 )
		return float3( 0.0, 0.0, 0.0 );
	return GmxLampModelLight( position, normal, ahead );
}

#endif // GMX_LAMPS_SLANG
