#pragma once

#include "gmx/patching/patch.h"

// UTIL_FindWaterSurface halves the height between two floats until it's under a unit. Past 2^24 floats are further
// apart than that and it never ends: a prop falling into water froze the server. Far out it runs in a query frame at
// the position

namespace gmx::server
{
	class WaterPatch final : public Patch
	{
	public:
		std::string_view Name() const override { return "server far water surfaces"; }
		std::string_view Module() const override { return "server.dll"; }
		std::expected<void, std::string> Apply(const ModuleImage& image) override;
	};
}
