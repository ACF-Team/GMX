#pragma once

#include "gmx/patching/site.h"

#include <cstddef>

// vphysics.dll's layouts for liquid_fluids.h (CreateFluidController 0x180017260 in 2026.09.17)

namespace gmx::vphysics::sites
{
	/// CPhysicsFluidController: its attacher, then its descriptor and its object
	inline constexpr Value<std::ptrdiff_t> FluidDescriptor = Value<std::ptrdiff_t>("CPhysicsFluidController's surface descriptor").With(Windows64, 0x10).With(LinuxDev64, 0x10);
	/// CLiquidSurfaceDescriptor: its CPhysicsObject
	inline constexpr Value<std::ptrdiff_t> DescriptorObject = Value<std::ptrdiff_t>("CLiquidSurfaceDescriptor's object").With(Windows64, 0x28).With(LinuxDev64, 0x28);
	/// calc_liquid_surface in its table (0x180017640)
	inline constexpr Value<std::size_t> LiquidSurfaceSlot = Value<std::size_t>("CLiquidSurfaceDescriptor::calc_liquid_surface's slot").With(Windows64, 1).With(LinuxDev64, 2);
	/// IVP_Controller_Buoyancy::relative_speed_of_current_in_objects_vicinity_old, three floats: how fast the liquid round a body
	/// goes with it by now
	inline constexpr Value<std::ptrdiff_t> BuoyancyTaken = Value<std::ptrdiff_t>("IVP_Controller_Buoyancy's speed of the liquid round it").With(Windows64, 0x20).With(LinuxDev64, 0x20);
}
