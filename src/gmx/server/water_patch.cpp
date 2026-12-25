#include "gmx/server/water_patch.h"

#include "gmx/engine/double_queries.h"
#include "gmx/hooking/detour.h"
#include "gmx/server/entities.h"
#include "gmx/server/water_sites.h"
#include "gmx/vphysics/constraint_frames.h"

#include <cmath>
#include <optional>

namespace gmx::server
{
	namespace
	{
		using FindWaterSurfaceFn = float (*)(const math::Vector3f* position, float minZ, float maxZ);

		struct State
		{
			std::optional<Detour> detour;
			FindWaterSurfaceFn original = nullptr;
		};

		State& Current()
		{
			static State state;
			return state;
		}

		float FindWaterSurfaceHook(const math::Vector3f* position, float minZ, float maxZ)
		{
			auto original = Current().original;
			math::Vector3d at(*position);
			if (engine::ThreadFrame() || !vphysics::IsFar(at))
				return original(position, minZ, maxZ);

			auto* entities = TrackedEntities();
			auto* floats = const_cast<math::Vector3f*>(position);
			math::Vector3f here;
			if (entities && entities->Origins().Tracks(floats))
			{
				at = entities->Origins().Read(floats);
				auto* bounds = entities->SurroundingBoundsOf(reinterpret_cast<std::byte*>(floats) - entities->Binary().absOriginOffset);
				if (bounds && bounds->doubleMaxs.z > bounds->doubleMins.z && std::abs(minZ - bounds->doubleMins.z) <= vphysics::FloatSlack(at.z) &&
					std::abs(maxZ - bounds->doubleMaxs.z) <= vphysics::FloatSlack(at.z))
				{
					// a prop's water level is how far up its own box the surface is
					double low = bounds->doubleMins.z - at.z, high = bounds->doubleMaxs.z - at.z;
					engine::QueryFrame frame(at);
					double part = (original(&here, static_cast<float>(low), static_cast<float>(high)) - low) / (high - low);
					if (minZ == maxZ)
						return part > 0.5 ? std::nextafter(minZ, INFINITY) : minZ;
					return static_cast<float>(minZ + part * (static_cast<double>(maxZ) - minZ));
				}
			}
			engine::QueryFrame frame(at);
			return static_cast<float>(at.z + original(&here, static_cast<float>(minZ - at.z), static_cast<float>(maxZ - at.z)));
		}
	}

	std::expected<void, std::string> WaterPatch::Apply(const ModuleImage& image)
	{
		auto found = sites::FindWaterSurface.Resolve(image);
		if (!found)
			return std::unexpected(found.error());
		auto detour = Detour::Create(reinterpret_cast<void*>(found->Address()), reinterpret_cast<void*>(&FindWaterSurfaceHook));
		if (!detour)
			return std::unexpected(detour.error());
		auto& state = Current();
		state.original = detour->Original<FindWaterSurfaceFn>();
		if (auto enabled = detour->Enable(); !enabled)
			return enabled;
		state.detour.emplace(std::move(*detour));
		return {};
	}
}
