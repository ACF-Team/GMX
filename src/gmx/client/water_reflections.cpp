#include "gmx/client/water_reflections.h"

#include "gmx/client/draw_host.h"
#include "gmx/client/game_files.h"
#include "gmx/engine/client_view_patch.h"
#include "gmx/engine/game_files.h"
#include "gmx/engine/map_bounds.h"
#include "gmx/log.h"
#include "gmx/world/map_water.h"
#include "shaderapi/gmx_shaderapi.h"

#include <chrono>
#include <cmath>
#include <optional>

namespace gmx::client
{
	namespace
	{
		struct State
		{
			std::uint64_t load = 0;
			/// Null when the map's can't be narrowed
			std::optional<world::MapWater> water;
			int leaf = -2;
			std::vector<std::uint8_t> seen;
		};

		State& Current()
		{
			static State state;
			return state;
		}

		bool Same(const math::Vector3d& a, const math::Vector3d& b)
		{
			return std::abs(a.x - b.x) < 2.0 && std::abs(a.y - b.y) < 2.0 && std::abs(a.z - b.z) < 2.0;
		}

		std::optional<world::MapWater> Read()
		{
			const auto map = engine::StockMapFile();
			const auto bounds = engine::MapBounds();
			if (map.empty() || !bounds)
				return std::nullopt;
			const auto start = std::chrono::steady_clock::now();
			auto water = world::ReadMapWater({
				[&](std::size_t offset, std::size_t size) { return engine::ReadGameFile(map, offset, size); },
				[](const std::string& path) { return LoadVmt(path); },
				[](const std::string& path) { return ReadGameFile(path); },
			});
			if (!water)
			{
				Log::Info("water: {}'s reflections are drawn whole: {}", map, water.error());
				return std::nullopt;
			}
			// another map can have been opened since
			if (!Same(water->min, bounds->min) || !Same(water->max, bounds->max))
			{
				Log::Info("water: {} isn't the map that loaded, reflections are drawn whole", map);
				return std::nullopt;
			}
			const std::chrono::duration<double, std::milli> took = std::chrono::steady_clock::now() - start;
			Log::Info("water: {} has {} pieces with a reflection{} ({:.0f} ms)", map, water->pieces.size(),
				water->moves ? ", some of them moving, so it's drawn whole" : "", took.count());
			if (water->moves || water->pieces.empty())
				return std::nullopt;
			return std::move(*water);
		}

		bool Narrow(const engine::ReflectedView& view, math::Frustum& narrowed)
		{
			auto& state = Current();
			auto* api = HostNow().ShaderApi();
			if (!api || !api->NarrowsReflections())
				return false;
			if (!state.water || state.load != engine::MapLoads())
				return false;
			if (state.leaf != view.mainLeaf)
			{
				state.leaf = view.mainLeaf;
				state.seen = state.water->SeenFrom(view.mainLeaf);
			}
			const auto axes = world::AxesOf(view.frustum);
			if (!axes)
				return false;
			// none in view: nothing shows it
			const auto part = world::ReflectionShown(*state.water, *axes, view.mainEye, state.seen).value_or(world::ViewPart{});
			narrowed = world::FrustumOf(view.frustum, *axes, part, view.eye);
			return true;
		}
	}

	void InstallWaterReflections()
	{
		engine::SetReflectionNarrower(&Narrow);
	}

	void ReadReflectingWater()
	{
		auto& state = Current();
		state.load = engine::MapLoads();
		state.water = HostNow().ShaderApi() ? Read() : std::nullopt;
		state.leaf = -2;
	}
}
