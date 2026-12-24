#pragma once

#include "gmx/patching/patch.h"

// With r_farz -1 and no farz from the map's fog, the far clipping plane is r_mapextents x sqrt(3): 28,378 units at
// its default, about 720 m. A GMX map reaches much further, so there the default becomes 2^30 units.
// With a near plane under 64 units a float projection matrix can't tell that from no far plane at all, and gmx_shaderapi's
// reversed depth is as exact without one.
// r_farz, the fog's farz and CalcView's zfar still win, as they do over the stock default.
// The near plane is 3 units. On a GMX map it
// goes out to an eighth of the way to the nearest thing the last view saw: the map's world by its boxes, and entities by
// their render bounds, without the player's own body around the eye or what it and its viewmodel carry. CalcView's
// znear still wins

namespace gmx::client
{
	class FarPlanePatch final : public Patch
	{
	public:
		std::string_view Name() const override { return "client view planes"; }
		std::string_view Module() const override { return "client.dll"; }
		std::expected<void, std::string> Apply(const ModuleImage& image) override;
	};
}
