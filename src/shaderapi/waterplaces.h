// Where water.hlsl's textures are for an eye, in doubles: a float has lost that a long way from the origin, or after days.
// What repeats is kept within once around, and each size it's read in has its own. One that's scaled after that jumps
// whenever the eye comes past an end of it

#pragma once

static const int GMX_WATER_RIPPLES = 4;
static const int GMX_WATER_FOAMS = 3;

struct WaterPlaces_t
{
	float ripples[GMX_WATER_RIPPLES][4];	// a size of ripples: from units to its texture turned, and where the origin is in it
	float foams[GMX_WATER_FOAMS][4];		// the foam's threads, its lines, and more threads that lie across the others: x from units to its texture, yz where the origin is in it
	float squares[4];						// which of the ground's squares, SQUARE wide, the origin is in, and where in it
	float patches[4];						// where it is in the patches of the two largest ripples
};

// origin: the view's, in the world. ripplesWide and foamWide: how many units their textures go over once
WaterPlaces_t WaterPlaces( const double ( &origin )[3], double time, double ripplesWide, double ripplesSpeed, double foamWide );

// What flows has patterns that lie along one of a few ways and slide that way, each at one speed for good. A place shows the three
// nearest to its own flow. None is ever bent, and two waters that flow alike there look alike
static const int GMX_WATER_WAYS = 24;
static const int GMX_WATER_PACES = 18;	// from 16 units a second on, each a quarter faster

struct WaterFlows_t
{
	// where the origin is in each: three sizes of ripples and the foam's groups, how far along in the low half and how far across in the high
	// one, in 65536ths of its texture
	unsigned int at[GMX_WATER_WAYS][GMX_WATER_PACES][4];
};

void WaterFlows( const double ( &origin )[3], double time, double ripplesWide, double ripplesSpeed, double foamWide, WaterFlows_t &flows );
