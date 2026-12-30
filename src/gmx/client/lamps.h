#pragma once

#include "gmx/client/light_above.h"
#include "gmx/level/level.h"

// A map's lamp posts are among its foliage: maps/<map>_lamps.txt says which models they are and what light they give
// (world/lamp_light.h)

namespace gmx::client
{
	/// None for a map without any. Main thread
	LightAbove::Lamps LampsOf(const level::Level& level);
}
