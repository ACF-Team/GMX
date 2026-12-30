#pragma once

#include "gmx/patching/patch.h"

#include <cstdint>

// What floats is held against its water's surface, a plane whose distance from the origin is a float: past 2^24 things
// float units too high or too low. Far out both the plane and what's in the water are taken relative to it for the
// controller's run. Liquids ask which controller that is (liquid_fluids.h)

namespace gmx::vphysics
{
	struct BuoyancySites
	{
		/// IVP_Controller_Buoyancy::do_simulation_controller, and IVP_Real_Object::get_m_world_f_object_AT it calls
		std::uintptr_t simulate = 0;
		std::uintptr_t objectMatrix = 0;

		static std::expected<BuoyancySites, std::string> Locate(const ModuleImage& image);
	};

	class BuoyancyPatch final : public Patch
	{
	public:
		std::string_view Name() const override { return "vphysics far buoyancy"; }
		std::string_view Module() const override { return "vphysics.dll"; }
		std::expected<void, std::string> Apply(const ModuleImage& image) override;
	};
}
