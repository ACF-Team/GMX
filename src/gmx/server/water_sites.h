#pragma once

#include "gmx/patching/site.h"

// server.dll's site for the water patch (water_patch.h)

namespace gmx::server::sites
{
	/// UTIL_FindWaterSurface(const Vector& position, float minz, float maxz) (0x18048e9c0 in 2026.09.17)
	inline constexpr Site FindWaterSurface = Site("UTIL_FindWaterSurface")
		.WithSignature(Windows64, "48 83 EC 78 F2 0F 10 01 48 8D 54 24 20 48 8B 0D ?? ?? ?? ?? 45 33 C0 0F 29 74 24 60 0F 28 F1 F3 0F 11 74 24 28")
		.WithSignature(LinuxDev64, "55 31 D2 48 89 E5 41 54 53 48 8D 5D E4 48 83 EC 20 48 8B 07 F3 0F 11 45 EC");
}
