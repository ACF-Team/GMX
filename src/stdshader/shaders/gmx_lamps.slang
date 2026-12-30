// The lamps' light and the windows', from a map of it seen from above that gmx_shaderapi draws (vklamps.cpp): squares round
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
	int4 gmx_lampFirst;				// x the finest square that's up to date, y 1 while lamps along streets are lit, z how many
									// gmx_lampNear has
	float4 gmx_lampRound;			// xy the middle of what those light, z how far from it, squared
	float4 gmx_lampNear[8][6];		// the lamps with shadows. xyz where its light is, w how bright it is.
									// Its falloff: constant, linear and quadratic, w how far away at most.
									// xy how far off it begins to fade and is gone, zw the cosines of a spot's angles, w under -1 for none.
									// x how it falls in between, yz which way it points, to its front and down, w how much goes behind it.
									// xy which way its front is, z how high it is over the ground, w how much its shadows show.
									// x the tangent its map goes to, y how far down it goes, z how wide its light is
};
// The squares from GMX_LAMP_NEAR on are for what's far off: rgb the light on what faces up, w where the lamps' heads are,
// over GMX_LAMP_HEIGHT. The others have rgb the light without how it falls to the side, w how far to the side it comes from over
// how high the lamp is, squared
[[vk::binding( 1, 1 )]] Sampler2DArray gmx_lampLight;
// How much of it walls get that face along x, against it, along y and against it
[[vk::binding( 2, 1 )]] Sampler2DArray gmx_lampFrom;
// x where the lamps' feet are, y 1 / how high they are
[[vk::binding( 3, 1 )]] Sampler2DArray gmx_lampHigh;
// How far under each of gmx_lampNear what it shines on first is, over how far down its map goes, looking straight down from it
[[vk::binding( 4, 1 )]] Sampler2DArray gmx_lampShadow;

#define GMX_LAMP_SQUARES 9
#define GMX_LAMP_NEAR 3
// A half ends at 65504, and a map can have towns higher than that
#define GMX_LAMP_HEIGHT 64.0
// How far from the first one's middle the next one has taken over, in units: 205 of its texels
#define GMX_LAMP_REACH 13120.0
// A texel of a shadow map, over its width
#define GMX_LAMP_SHADOW_TEXEL ( 1.0 / 1024.0 )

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

// How much of a lamp's light gets to a place on its shadow map. nearer: how far down that is, over how far the map goes
float GmxLampOpen( int lamp, float2 at, float nearer )
{
	float2 place = at / GMX_LAMP_SHADOW_TEXEL - 0.5, corner = floor( place ), share = place - corner;
	float4 found = step( nearer, gmx_lampShadow.Gather( float3( ( corner + 1.0 ) * GMX_LAMP_SHADOW_TEXEL, float( lamp ) ) ) );
	return lerp( lerp( found.w, found.z, share.x ), lerp( found.x, found.y, share.x ), share.y );
}

// The same with the light as wide as it is: a shadow's edge is softer the further it falls
// slope: how 1 / nearer changes along the map
float GmxLampOpenSoft( int lamp, float2 at, float nearer, float2 slope, float texel )
{
	float2 before = 0.0;	// how far down what's in between is, in all, and how many
	for ( int k = 0; k < 4; k++ )
	{
		float2 off = ( float2( k & 1, k >> 1 ) * 5.0 - 2.5 ) * GMX_LAMP_SHADOW_TEXEL;
		float4 found = gmx_lampShadow.Gather( float3( at + off, float( lamp ) ) );
		float4 blocks = step( found, nearer / ( 1.0 + nearer * max( dot( slope, off ), 0.0 ) ) );
		before.x += dot( found, blocks );
		before.y += dot( blocks, 1.0 );
	}
	if ( before.y == 0.0 )
		return 1.0;
	before.x /= before.y;
	float wide = gmx_lampNear[lamp][5].z * 0.5 * ( nearer - before.x ) / before.x / texel;
	wide = clamp( wide, 0.8, 7.0 ) * GMX_LAMP_SHADOW_TEXEL;
	float open = 0.0;
	for ( int k = 0; k < 12; k++ )
	{
		// a golden angle's turn from one to the next, evenly over a disc
		float2 way;
		sincos( float( k ) * 2.39996323, way.y, way.x );
		way *= sqrt( ( float( k ) + 0.5 ) / 12.0 ) * wide;
		open += GmxLampOpen( lamp, at + way, nearer / ( 1.0 + nearer * max( dot( slope, way ), 0.0 ) ) );
	}
	return open / 12.0;
}

// lamps.frag's Shine: a lamp's light on the ground that far to the side of it
float GmxLampShine( int lamp, float2 away )
{
	float4 place = gmx_lampNear[lamp][0], falls = gmx_lampNear[lamp][1], ends = gmx_lampNear[lamp][2], spot = gmx_lampNear[lamp][3], front = gmx_lampNear[lamp][4];
	float d = sqrt( dot( away, away ) + front.z * front.z ), fall = min( d, falls.w ), ahead = dot( away, front.xy ) / d;
	float left = saturate( ( ends.y - d ) / ( ends.y - ends.x ) );
	float light = place.w * front.z / ( d * max( falls.x + fall * ( falls.y + fall * falls.z ), 1e-6 ) );
	light *= left * left * left * ( left * ( left * 6.0 - 15.0 ) + 10.0 ) * lerp( spot.w, 1.0, smoothstep( -0.6, 0.1, ahead ) );
	if ( ends.w > -1.5 )
	{
		float cone = max( ahead * spot.y + front.z / d * spot.z, 0.0 );
		light *= cone * pow( saturate( ( cone - ends.w ) / max( ends.z - ends.w, 1e-4 ) ), spot.x );
	}
	return light;
}

// How much of the light on the ground there reaches a place, with what's in between it and the lamps near the view. ground: how
// bright that is. soft: with as many looks as a pixel needs, a vertex does with one
float GmxLampShadows( float3 position, float3 normal, float ground, bool soft )
{
	float2 middle = position.xy - gmx_lampRound.xy;
	if ( gmx_lampFirst.z == 0 || dot( middle, middle ) > gmx_lampRound.z || ground <= 1e-4 )
		return 1.0;
	float hidden = 0.0, all = 0.0;
	for ( int i = 0; i < gmx_lampFirst.z; i++ )
	{
		float3 away = position - gmx_lampNear[i][0].xyz;
		float down = -away.z;
		if ( down <= 1.0 || dot( away.xy, away.xy ) >= gmx_lampNear[i][2].y * gmx_lampNear[i][2].y )
			continue;
		float light = GmxLampShine( i, away.xy );
		all += light;
		float wide = down * gmx_lampNear[i][5].x, shows = light * gmx_lampNear[i][4].w;
		// d3d9 draws half a texel further along
		float2 at = 0.5 + 0.5 * GMX_LAMP_SHADOW_TEXEL - away.yx * ( 0.5 / wide );
		// the map ends before the light does
		shows *= saturate( 9.0 - 18.0 * max( abs( at.x - 0.5 ), abs( at.y - 0.5 ) ) );
		if ( shows < 0.01 * ground )
			continue;
		float texel = 2.0 * wide * GMX_LAMP_SHADOW_TEXEL, farthest = gmx_lampNear[i][5].y;
		// a level surface is as far down everywhere on the map, others go by this. What's turned from the lamp is dark anyway
		float2 slope = normal.yx * ( 2.0 * gmx_lampNear[i][5].x * farthest / max( -dot( normal, away ), 0.05 * down ) );
		float nearer = max( down - 1.0 - 0.3 * texel, 1.0 ) / farthest;
		nearer /= 1.0 + nearer * dot( abs( slope ), GMX_LAMP_SHADOW_TEXEL );
		hidden += shows * ( 1.0 - ( soft ? GmxLampOpenSoft( i, at, nearer, slope, texel ) : GmxLampOpen( i, at, nearer ) ) );
	}
	return 1.0 - saturate( hidden / max( all, ground ) );
}

float3 GmxLampLightOn( int square, float3 position, float3 normal, bool soft )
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
		return light.rgb * ( saturate( ( light.w * GMX_LAMP_HEIGHT - high ) * ( 1.0 / 200.0 ) ) * ( 0.46 + 0.54 * saturate( normal.z ) ) );
	float2 lamp = gmx_lampHigh.SampleLevel( at, 0.0 ).xy;
	// how far under the lamps' heads, 1 at their feet: from nearer they're further to the side. Well under their feet there's a
	// bridge or the ground in between
	float under = 1.0 - ( high - lamp.x ) * lamp.y, near = max( under, 0.65 );
	float level = 1.0 / ( 1.0 + light.w );
	light.rgb *= GmxLampShadows( position, normal, dot( light.rgb, float3( 0.2126, 0.7152, 0.0722 ) ) * min( level, 8.0 * level * level ), soft );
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

float3 GmxLampLight( float3 position, float3 normal, float ahead, bool soft = true )
{
	float next;
	int square = GmxLampSquare( position, ahead, next );
	float3 light = GmxLampLightOn( square, position, normal, soft );
	if ( next > 0.0 )
		light = lerp( light, GmxLampLightOn( square + 1, position, normal, soft ), saturate( next ) );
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
	return GmxLampModelLight( GmxLampLight( position, normal, ahead, false ) );
}

#endif // GMX_LAMPS_SLANG
