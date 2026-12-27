#pragma once

#include "gmx/partition/spatial_grid.h"

#include <cstdint>
#include <optional>
#include <string>

namespace gmx::engine
{
	/// The world's bounds, as the engine gave them to the partition at map load
	std::optional<partition::Bounds> MapBounds();
	/// At map load. The map's GMX level, if it's a GMX map, becomes the current one
	void SetMapBounds(const partition::Bounds& bounds);
	void ForgetMapBounds();

	/// How many maps have loaded, to tell one load from the next
	std::uint64_t MapLoads();

	/// The stock map that loaded last, as "maps/x.bsp". Empty for a GMX map
	std::string StockMapFile();

	/// Outside the map's bounds, where there's no world
	bool OutsideMap(const partition::Bounds& box);

	/// Outside the map, or anywhere on a GMX map: its own BSP is only a stub
	bool InOpenSpace(const math::Vector3d& point);
}
