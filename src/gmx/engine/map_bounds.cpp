#include "gmx/engine/map_bounds.h"

#include "gmx/engine/handshake_patch.h"
#include "gmx/engine/map_files_patch.h"
#include "gmx/level/level.h"
#include "gmx/log.h"
#include "gmx/vphysics/level_physics.h"

#include <atomic>
#include <mutex>

namespace gmx::engine
{
	namespace
	{
		struct State
		{
			std::mutex mutex;
			std::optional<partition::Bounds> map;
			std::string stockFile;
			std::atomic<std::uint64_t> loads = 0;
		};

		State& Current()
		{
			static State state;
			return state;
		}
	}

	std::optional<partition::Bounds> MapBounds()
	{
		auto& state = Current();
		std::scoped_lock lock(state.mutex);
		return state.map;
	}

	void SetMapBounds(const partition::Bounds& bounds)
	{
		auto& state = Current();
		{
			std::scoped_lock lock(state.mutex);
			state.map = bounds;
			state.stockFile = LastOpenedStockMap();
		}
		++state.loads;
		auto level = LastOpenedLevel();
		level::SetCurrentLevel(level);
		if (level)
		{
			Log::Info("map {}: GMX map on", level->name);
			GmxLevelLoaded();
		}
		else
		{
			// the server's are only updated while GMX is on. Without a level both let go of the last one's
			vphysics::UpdateLevelPhysics(std::span<const math::Vector3d>{});
			vphysics::LevelInstanceShapes();
		}
	}

	void ForgetMapBounds()
	{
		auto& state = Current();
		std::scoped_lock lock(state.mutex);
		state.map.reset();
		level::SetCurrentLevel(nullptr);
	}

	std::uint64_t MapLoads()
	{
		return Current().loads.load();
	}

	std::string StockMapFile()
	{
		auto& state = Current();
		std::scoped_lock lock(state.mutex);
		return state.stockFile;
	}

	bool OutsideMap(const partition::Bounds& box)
	{
		auto map = MapBounds();
		return map && !partition::Overlaps(box, *map);
	}

	bool InOpenSpace(const math::Vector3d& point)
	{
		return OutsideMap({point, point}) || level::CurrentLevel() != nullptr;
	}
}
