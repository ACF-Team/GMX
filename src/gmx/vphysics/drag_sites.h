#pragma once

#include "gmx/patching/site.h"

#include <cstddef>

// vphysics.dll's sites for drag (drag_patch.h)

namespace gmx::vphysics::sites
{
	/// sub_180016370 in 2026.09.17: for each core, its object's drag along its speed (sub_18001BC60) and around its spin
	/// (sub_18001BB20), times the air density at +8 and the step
	inline constexpr Site DragSimulation = Site("CDragController::do_simulation_controller")
		.WithSignature(Windows64,
			"48 8B C4 48 89 78 20 41 55 41 56 41 57 48 83 EC 60 41 0F B7 78 02 4D 8B E8 48 83 EF 01 4C 8B F2 4C 8B F9 0F 88")
		.WithSignature(LinuxDev64,
			"0F B7 4A 02 85 C9 0F 84 ?? ?? ?? ?? 55 48 89 C8 48 89 E5 41 57 41 56 49 89 D6 8D 51 FF 41 55 49 89 F5 41 54 49 89 FC "
			"53 48 63 DA 89 D2 48 29 D0 48 83 EC 18 48 C1 E3 03 48 8D 04 C5 F0 FF FF FF");

	/// The air density, which SetAirDensity writes
	inline constexpr Value<std::ptrdiff_t> DragAirDensity =
		Value<std::ptrdiff_t>("CDragController air density").With(Windows64, 0x8).With(LinuxDev64, 0x8);
	/// IVP_Real_Object::client_data, the CPhysicsObject
	inline constexpr Value<std::ptrdiff_t> IvpObjectClientData =
		Value<std::ptrdiff_t>("IVP_Real_Object client data").With(Windows64, 0x100).With(LinuxDev64, 0x100);
}
