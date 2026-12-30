#pragma once

#include "vkdevice.h"
#include "waterplaces.h"

// water.hlsl's View
struct WaterView_t
{
	float across[4], up[4], ahead[4];
	float middle[4];
	float port[4];
	float depths[4];
	float light[4];
	float ground[3][4];
	float surface[4];
	float depthRow[4];
	float quality[4];
	float paint[5][4];
	float air[4], airPixel[4], airRay[4], airVolume[4], airShell[2][4], airLand[2][4], airSky[3][4], airWorld[3][4];
	float bend[5][4];
	GmxSun_t sun;
};

// Its Material: a GmxWaterLook's numbers, and what goes by where the eye is and the time
struct WaterMaterial_t
{
	float numbers[GMX_WATER_NUMBERS][4];
	WaterPlaces_t places;
	int has[4];
	float constants[4][4];
	WaterFlows_t flows;	// for what flows alone
};

// A piece of it
struct WaterPiece_t
{
	float corners[4][2];
	float height;
	float parts;	// how many it's drawn in each way
};
