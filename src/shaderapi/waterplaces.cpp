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

// Each larger one is as much larger as it can be without coming round together with the ones before it
static const double sizes[GMX_WATER_RIPPLES] = { 1.0, 2.618, 7.93, 25.1 };

WaterPlaces_t WaterPlaces( const double ( &origin )[3], double time, double ripplesWide, double ripplesSpeed, double foamWide )
{
	WaterPlaces_t p = {};
	// each goes its own way
	static const double turns[GMX_WATER_RIPPLES] = { 0.35, -0.55, 0.9, -0.15 }, ways[GMX_WATER_RIPPLES] = { 0.2, 2.9, -0.7, 0.9 };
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

// How far round it is, in 65536ths
static unsigned int Part( double x )
{
	return (unsigned int)( ( x - (double)(long long)x ) * 65536.0 + 65536.0 ) & 0xffffu;
}

void WaterFlows( const double ( &origin )[3], double time, double ripplesWide, double ripplesSpeed, double foamWide, WaterFlows_t &flows )
{
	// ripples go with the flow, some a bit ahead and some behind
	static const double ahead[3] = { 0.3, -0.3, 0.3 };
	const double wide = ripplesWide > 1.0 ? ripplesWide : 1.0, foam = foamWide > 1.0 ? foamWide : 1.0;
	for ( int way = 0; way < GMX_WATER_WAYS; way++ )
	{
		const double turn = way * ( 6.283185307179586 / GMX_WATER_WAYS ), c = std::cos( turn ), s = std::sin( turn );
		const double along = c * origin[0] + s * origin[1], across = c * origin[1] - s * origin[0];
		double fast = 16.0;
		for ( int pace = 0; pace < GMX_WATER_PACES; pace++, fast *= 1.25 )
		{
			// water.hlsl's: one of three is mirrored and one is larger, no two next to each other are alike
			const int kind = ( way + pace ) % 3;
			const double larger = kind == 2 ? 1.13 : 1.0, longer = 1.25 + 0.125 * pace, side = kind == 1 ? -1.0 : 1.0;
			for ( int i = 0; i < 4; i++ )
			{
				const double size = larger * ( i < 3 ? wide * sizes[i] : foam * 6.0 ), length_ = size * ( i < 3 ? longer : 4.0 );
				const double speed = fast + ( i < 3 ? ahead[i] * ripplesSpeed * std::sqrt( size ) : 0.0 );
				const double own = way * 0.377 + pace * 0.619 + i * 0.211;
				flows.at[way][pace][i] = Part( ( along - speed * time ) / length_ + own ) | Part( side * across / size + own * 1.7 ) << 16;
			}
		}
	}
}
