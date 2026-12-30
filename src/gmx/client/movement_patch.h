#pragma once

#include "gmx/patching/patch.h"

// The client's own running of its player's moves, which has to come out as the server's: rivers carry the player in it
// (engine/liquid_current.h)

namespace gmx::client
{
	class MovementPatch final : public Patch
	{
	public:
		std::string_view Name() const override { return "client river currents"; }
		std::string_view Module() const override { return "client.dll"; }
		std::expected<void, std::string> Apply(const ModuleImage& image) override;
	};
}
