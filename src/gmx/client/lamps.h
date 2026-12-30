#pragma once

#include "gmx/client/light_above.h"
#include "gmx/client/light_switches.h"
#include "gmx/level/level.h"

namespace gmx::client
{
	/// A map's lights (gmxmap::Light) where they shine: in the world, and on every plant of the foliage that has them. Those in the world
	/// shine on what's under them first. None for a map without any. Main thread
	LightAbove::Lamps LampsOf(const level::Level& level, const LightSwitches& switches);
}
