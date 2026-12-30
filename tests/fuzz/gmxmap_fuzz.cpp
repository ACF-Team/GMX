#include "gmx/level/level.h"
#include "gmx/level/level_trace.h"
#include "gmx/world/lamp_light.h"
#include "gmxmaplib.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>

namespace level = gmx::level;

// A GMX map as a client reads one it's joined on: the file, then the level, then some traces through it
// and what its lamps give
extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size)
{
	gmxmap::Map map;
	std::string error;
	auto range = size % 3 == 0 ? level::LightRange::None : size % 3 == 1 ? level::LightRange::Ldr : level::LightRange::Hdr;
	auto unread = level::UnreadLightLumps(range);
	if (!gmxmap::Load(data, size, map, &error, &unread))
		return 0;
	auto loaded = level::Level::Load("fuzz", std::move(map), range, size % 2 ? level::VertexUse::Drawn : level::VertexUse::Shape);
	if (!loaded)
		return 0;

	const auto& made = **loaded;
	if (made.light.Baked())
		static_cast<void>(made.light.TakeMeshLightmaps());
	// down through the middle of the first few tiles
	for (std::size_t t = 0; t < made.tiles.size() && t < 4; ++t)
	{
		const auto& tile = made.tiles[t];
		double tileSize = made.world.tileSize;
		gmx::math::Vector3d centre{(tile.index[0] + 0.5) * tileSize, (tile.index[1] + 0.5) * tileSize, tile.index[2] * tileSize};
		gmx::math::Vector3d from{centre.x, centre.y, centre.z + 8192.0};
		level::Trace(made, from, {0.0, 0.0, -16384.0}, {}, 0xFFFFFFFFu);
		level::Trace(made, from, {tileSize * 0.3, -tileSize * 0.2, -16384.0}, {16.0, 16.0, 36.0}, 0xFFFFFFFFu);
		level::PointContents(made, centre);
	}
	// what its lamps give goes to the shaders as it is
	for (const auto& light : made.lights)
	{
		for (const float high : {8.0f, 500.0f, 16000.0f})
		{
			const auto shape = gmx::world::ShapeOf(light, 1.5f, high);
			const auto flux = gmx::world::FluxOf(shape, high);
			if (!std::isfinite(flux.ground) || !std::isfinite(flux.walls) || !(flux.ground >= 0.0f) || !(shape.fadeTo > shape.fadeFrom) || shape.fadeTo > 2.0f * gmx::world::LampReach)
				std::abort();
		}
	}
	return 0;
}
