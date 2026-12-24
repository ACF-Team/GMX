#pragma once

#include "vkdevice.h"

// air.glsl's Air
struct AirConstants_t
{
	struct
	{
		float up[4], size[4], rows[3][4], extents[4];
	} airs[GMX_AIRS];
	struct
	{
		float way[4], light[4];
	} stars[GMX_AIR_STARS];
	float view[3][4];
	float middle[4];
	float volume[4];
	float night[4];
	float space[3][4];
	float ground[4];
	float target[4];
	int count[4];
};
