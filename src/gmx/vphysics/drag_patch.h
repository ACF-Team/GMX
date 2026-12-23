#pragma once

#include "gmx/patching/patch.h"

// Drag by the air where each object is. vphysics has one air density for a whole physics environment and drags by speed
// in the world. With a physical gmx_atmosphere, or a map whose airdensity isn't 1, vphysics' own drag is run for each
// object with the density at its place, on its speed and spin against the air's there. Without, it's run as it is

namespace gmx::vphysics
{
	class DragPatch final : public Patch
	{
	public:
		std::string_view Name() const override { return "vphysics drag by place"; }
		std::string_view Module() const override { return "vphysics.dll"; }
		std::expected<void, std::string> Apply(const ModuleImage& image) override;
	};
}
