// A heightmap's ground materials' own looks (gmx/world/ground_look.h), which gmx_shaderapi gives every draw
// (gmx_shaderapi.h's GmxGroundConstants). Positions are in the frame the engine draws in

#ifndef GMX_GROUND_SLANG
#define GMX_GROUND_SLANG

[[vk::binding( 28, 0 )]] cbuffer GmxGround
{
	float4 gmx_groundAxisX;			// xyz the heightmap's x, w 1 while the draw is ground
	float4 gmx_groundAxisY;			// xyz its y, w how many of the layers it has
	// a layer each
	float4 gmx_groundTexture[4];	// from a place along the axes to the texture's: scale, then offset
	float4 gmx_groundBreak[4];		// to the breakup's noise the same way, scale 0 without
	float4 gmx_groundPatches[4];	// to the patches' noise: scale, how ragged, offset
	float4 gmx_groundTints[4];		// to the tints' noise: scale, relief in units, offset
	float4 gmx_groundTint1[4];		// w its slot in the heightmap
	float4 gmx_groundTint2[4];
	float4 gmx_groundGrowth[4];		// rgb the layer's grass from far off, w how much of it that covers
	float4 gmx_groundGrowthFade;	// xy how far from the eye that comes in from and is all there, z 1 with gmx_groundNoise
};
// GmxGroundNoise with the seed 17, over all the cells it repeats after
[[vk::binding( 5, 1 )]] Sampler2DArray<float> gmx_groundNoise;

float GmxGroundHash( uint2 cell, uint seed )
{
	uint h = cell.x * 0x1F123BB5u ^ cell.y * 0x5F356495u ^ seed * 0x9E3779B9u;
	h = ( h ^ ( h >> 15 ) ) * 0x2C1B3C6Du;
	h = ( h ^ ( h >> 12 ) ) * 0x297A2D39u;
	h ^= h >> 15;
	return float( h >> 8 ) * ( 1.0 / 16777216.0 );
}

float GmxGroundOctave( float2 p, uint seed )
{
	float2 low = floor( p ), f = p - low;
	f = f * f * ( 3.0 - 2.0 * f );
	uint2 a = uint2( int2( low ) ) & 255u, b = uint2( int2( low ) + 1 ) & 255u;
	return lerp( lerp( GmxGroundHash( a, seed ), GmxGroundHash( uint2( b.x, a.y ), seed ), f.x ),
		lerp( GmxGroundHash( uint2( a.x, b.y ), seed ), GmxGroundHash( b, seed ), f.x ), f.y );
}

float GmxGroundNoise( float2 p, uint seed )
{
	return GmxGroundOctave( p, seed ) * 0.5 + GmxGroundOctave( p * 2.0, seed + 1u ) * 0.25 + GmxGroundOctave( p * 4.0, seed + 2u ) * 0.15 +
		GmxGroundOctave( p * 8.0, seed + 3u ) * 0.1;
}

// Its last octave only where that's wider than a pixel, which is this many of the noise's cells across
float GmxGroundNoise( float2 p, uint seed, float across )
{
	return across < 0.125 ? GmxGroundNoise( p, seed ) :
		GmxGroundOctave( p, seed ) * 0.5 + GmxGroundOctave( p * 2.0, seed + 1u ) * 0.25 + GmxGroundOctave( p * 4.0, seed + 2u ) * 0.15 + 0.05;
}

float GmxGroundPatch( float weight, float noise, float patches )
{
	float under = 1.0 / ( 1.0 + exp( -( noise - 0.5 ) * 13.0 ) );
	float t = saturate( ( under - ( 1.0 - weight ) * 1.1 + 0.1 ) * 10.0 );
	return lerp( weight, t * t * ( 3.0 - 2.0 * t ), patches );
}

// A layer's texture at a place on the ground. across: how wide the pixel is there, in units
float3 GmxGroundLayer( Sampler2D s, int layer, float2 at, float2 atDx, float2 atDy, float across, float growth )
{
	float2 scale = gmx_groundTexture[layer].xy, uv = at * scale + gmx_groundTexture[layer].zw;
	float2 uvDx = atDx * scale, uvDy = atDy * scale;
	float3 colour;
	// with a repeat every few pixels it's its mean, wherever it's laid
	float2 repeats = max( abs( uvDx ), abs( uvDy ) );
	if ( max( repeats.x, repeats.y ) > 4.0 )
		colour = s.SampleLevel( uv, 16.0 ).rgb;
	else if ( gmx_groundBreak[layer].x > 0.0 && max( repeats.x, repeats.y ) < 0.5 )
	{
		// two of eight places on the texture, fading from one to the next as the noise goes up
		float pick = GmxGroundOctave( at * gmx_groundBreak[layer].xy + gmx_groundBreak[layer].zw, 7u ) * 8.0;
		uint low = uint( pick );
		float2 a = float2( GmxGroundHash( uint2( low, 3u ), 11u ), GmxGroundHash( uint2( low, 5u ), 13u ) );
		float2 b = float2( GmxGroundHash( uint2( low + 1u, 3u ), 11u ), GmxGroundHash( uint2( low + 1u, 5u ), 13u ) );
		float3 one = s.SampleGrad( uv + a, uvDx, uvDy ).rgb, two = s.SampleGrad( uv + b, uvDx, uvDy ).rgb;
		colour = lerp( one, two, smoothstep( 0.2, 0.8, pick - float( low ) - 0.1 * dot( one - two, float3( 1, 1, 1 ) ) ) );
	}
	else
		colour = s.SampleGrad( uv, uvDx, uvDy ).rgb;
	// soft enough to go without its finer octaves sooner, and for a texture's eight steps a cell
	float2 place = at * gmx_groundTints[layer].x + gmx_groundTints[layer].zw;
	float along;
	if ( gmx_groundGrowthFade.z > 0.5 )
	{
		const float cells = 1.0 / 256.0;
		along = gmx_groundNoise.SampleGrad( float3( ( place + 0.0625 ) * cells, 0.0 ), atDx * ( gmx_groundTints[layer].x * cells ), atDy * ( gmx_groundTints[layer].x * cells ) );
	}
	else
		along = across * gmx_groundTints[layer].x < 0.06 ? GmxGroundNoise( place, 17u ) : GmxGroundOctave( place, 17u ) * 0.5 + GmxGroundOctave( place * 2.0, 18u ) * 0.25 + 0.125;
	float3 tint = lerp( gmx_groundTint1[layer].rgb, gmx_groundTint2[layer].rgb, smoothstep( 0.25, 0.75, along ) );
	return lerp( colour * tint, gmx_groundGrowth[layer].rgb * tint, gmx_groundGrowth[layer].w * growth );
}

// The layers over each other by their weights (y z w for the second on), and the normal with their relief on it
float3 GmxGround( Sampler2D s0, Sampler2D s1, Sampler2D s2, Sampler2D s3, float4 weights, float3 position, float3 eye, inout float3 normal )
{
	float2 at = float2( dot( position, gmx_groundAxisX.xyz ), dot( position, gmx_groundAxisY.xyz ) );
	float2 atDx = ddx( at ), atDy = ddy( at );
	float across = max( max( length( atDx ), length( atDy ) ), 1e-4 );
	float w[4] = { 1.0, weights.y, weights.z, weights.w };
	int count = int( gmx_groundAxisY.w );
	for ( int k = 1; k < 4; k++ )
	{
		if ( k >= count )
		{
			w[k] = 0.0;
			continue;
		}
		float4 patches = gmx_groundPatches[k];
		// patches narrower than a pixel are their mix again
		float ragged = patches.y * saturate( 2.0 - across * patches.x * 8.0 );
		if ( ragged > 0.0 && w[k] > 0.0 && w[k] < 1.0 )
			w[k] = GmxGroundPatch( w[k], GmxGroundNoise( at * patches.x + patches.zw, 23u + uint( gmx_groundTint1[k].w ), across * patches.x ), ragged );
	}
	// the grass itself is most of what's seen up close
	float growth = smoothstep( gmx_groundGrowthFade.x, gmx_groundGrowthFade.y, distance( position, eye ) );
	// how much of each is left once those over it are on
	float left = 1.0, relief = 0.0;
	float3 colour = float3( 0, 0, 0 );
	for ( int k = 3; k >= 0; k-- )
	{
		float share = left * w[k];
		left -= share;
		if ( share < 1.0 / 512.0 )
			continue;
		float3 layer = k == 0 ? GmxGroundLayer( s0, 0, at, atDx, atDy, across, growth ) : k == 1 ? GmxGroundLayer( s1, 1, at, atDx, atDy, across, growth ) :
			k == 2 ? GmxGroundLayer( s2, 2, at, atDx, atDy, across, growth ) : GmxGroundLayer( s3, 3, at, atDx, atDy, across, growth );
		colour += layer * share;
		relief += gmx_groundTints[k].y * share;
	}
	// as bumpy as the texture's light and dark, from pixel to pixel
	float strength = relief * saturate( 1.5 - across * 0.5 );
	if ( strength != 0.0 )
	{
		float height = sqrt( dot( colour, float3( 0.2125, 0.7154, 0.0721 ) ) ) * strength;
		float3 dx = ddx( position ), dy = ddy( position ), r1 = cross( dy, normal ), r2 = cross( normal, dx );
		float area = dot( dx, r1 );
		float3 slope = sign( area ) * ( ddx( height ) * r1 + ddy( height ) * r2 );
		normal = normalize( abs( area ) * normal - slope );
	}
	return colour;
}

#endif // GMX_GROUND_SLANG
