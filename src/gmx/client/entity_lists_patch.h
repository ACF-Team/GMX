#pragma once

#include "gmx/patching/patch.h"

// The game's work for entities that grows with the square of how many there are, without it: a shadow that moves looks at every
// entity in its leaves, an entity that moves at every shadow in them, and see-through entities are sorted by comparing each with
// each. On a GMX map nearly all of the map is one leaf. What's drawn is the same on any map

namespace gmx::client
{
	class EntityListsPatch final : public Patch
	{
	public:
		std::string_view Name() const override { return "entity lists"; }
		std::string_view Module() const override { return "client.dll"; }
		std::expected<void, std::string> Apply(const ModuleImage& image) override;
	};
}
