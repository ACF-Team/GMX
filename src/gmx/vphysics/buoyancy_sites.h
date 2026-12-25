#pragma once

#include "gmx/patching/site.h"

#include <cstddef>

// vphysics.dll's sites for the buoyancy patch (buoyancy_patch.h)

namespace gmx::vphysics::sites
{
	/// IVP_Controller_Buoyancy::do_simulation_controller (0x18008bce0 in 2026.12.03), fifth in the vtable whose
	/// get_controller_name gives "sys:buoyancy"
	inline constexpr Site BuoyancySimulate = Site("IVP_Controller_Buoyancy::do_simulation_controller")
		.WithSignature(Windows64,
			"40 55 53 57 41 54 41 55 48 8D AC 24 ?? ?? ?? ?? 48 81 EC ?? ?? ?? ?? 48 8B 5A 08 48 8B F9 48 8B 49 08 4C 8B EA 48 8B 57 10")
		.WithSignature(LinuxDev64,
			"55 48 8D 15 ?? ?? ?? ?? 48 89 E5 41 57 49 89 FF 41 56 41 55 41 54 53 48 81 EC 98 01 00 00 48 8B 7F 08");
	/// In it: each object's matrix (0x180073b80)
	inline constexpr Site BuoyancyObjectMatrix = Site("IVP_Controller_Buoyancy's get_m_world_f_object_AT call")
		.WithSignature(Windows64, "48 8B 4F 38 48 8D 55 60 49 8B 0C 0E E8 {objectMatrix:rel32}")
		.WithSignature(LinuxDev64, "49 8B 45 38 4C 89 F6 48 8B 3C 18 E8 {objectMatrix:rel32}");

	/// IVP_Controller_Buoyancy's core
	inline constexpr Value<std::ptrdiff_t> BuoyancyCore =
		Value<std::ptrdiff_t>("IVP_Controller_Buoyancy's core").With(Windows64, 0x10).With(LinuxDev64, 0x10);
}
