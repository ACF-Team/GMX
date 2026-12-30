#include "waterplaces.h"

#include <cmath>

// water.hlsl's
static const double SQUARE = 4096.0;
static const double PATCH = 0.7;

// x, less all the times it's gone around
static float Around( double x, double around = 1.0 )
{
	return (float)( x - std::floor( x / around ) * around );
}

WaterPlaces_t WaterPlaces( const double ( &origin )[3], double time, double ripplesWide, double ripplesSpeed, double foamWide )
{
	WaterPlaces_t p = {};
	// each larger one is as much larger as it can be without coming round together with the ones before it, and goes its own way
	static const double sizes[GMX_WATER_RIPPLES] = { 1.0, 2.618, 7.93, 25.1 }, turns[GMX_WATER_RIPPLES] = { 0.35, -0.55, 0.9, -0.15 }, ways[GMX_WATER_RIPPLES] = { 0.2, 2.9, -0.7, 0.9 };
	const double wide = ripplesWide > 1.0 ? ripplesWide : 1.0;
	for ( int i = 0; i < GMX_WATER_RIPPLES; i++ )
	{
		const double size = wide * sizes[i], c = std::cos( turns[i] ) / size, s = std::sin( turns[i] ) / size;
		// waves of a length go as fast as its square root
		const double gone = ripplesSpeed * std::sqrt( size ) * time / size;
		const double at[2] = { c * origin[0] - s * origin[1] + std::cos( ways[i] ) * gone, s * origin[0] + c * origin[1] + std::sin( ways[i] ) * gone };
		p.ripples[i][0] = (float)c;
		p.ripples[i][1] = (float)s;
		p.ripples[i][2] = Around( at[0] );
		p.ripples[i][3] = Around( at[1] );
		// the two largest have patches, PATCH of a texture's width, which come round after 256
		const int patches = i - ( GMX_WATER_RIPPLES - 2 );
		for ( int axis = 0; patches >= 0 && axis < 2; axis++ )
			p.patches[patches * 2 + axis] = Around( at[axis] * PATCH, 256.0 );
	}

	static const double foams[GMX_WATER_FOAMS] = { 1.0, 0.043, 1.93 };
	const double foam = foamWide > 1.0 ? foamWide : 1.0;
	for ( int i = 0; i < GMX_WATER_FOAMS; i++ )
	{
		const bool across = i == 2;
		p.foams[i][0] = (float)( foams[i] / foam );
		p.foams[i][1] = Around( origin[across ? 1 : 0] * foams[i] / foam + ( across ? 0.37 : 0.0 ) );
		p.foams[i][2] = Around( origin[across ? 0 : 1] * foams[i] / foam + ( across ? 0.37 : 0.0 ) );
	}

	for ( int i = 0; i < 2; i++ )
	{
		p.squares[i] = (float)std::floor( origin[i] / SQUARE );
		p.squares[2 + i] = Around( origin[i], SQUARE );
	}
	return p;
}
