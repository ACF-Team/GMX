#pragma once

#include "gmx/math/vector.h"
#include "gmx/patching/patch.h"

#include <cstdint>

// After an entity moved the engine looks for the triggers its box went through (or, for a trigger, for what's in it) with
// rays from float origins. Far out that happens in an entity frame at its double origin, when the partition has
// anything there to touch at all

namespace gmx::server
{
	struct TouchSites
	{
		/// CVEngineServer::SolidMoved and TriggerMoved
		std::uintptr_t solidMoved = 0;
		std::uintptr_t triggerMoved = 0;

		static std::expected<TouchSites, std::string> Locate(const ModuleImage& engine);
	};

	/// While it lives, where an entity came from in double: the engine is only told the float
	class MoveStart
	{
	public:
		MoveStart(const std::byte* entity, const math::Vector3d& origin);
		~MoveStart();
		MoveStart(const MoveStart&) = delete;
		MoveStart& operator=(const MoveStart&) = delete;

	private:
		const std::byte* outerEntity_;
		math::Vector3d outerOrigin_;
	};

	class TouchPatch final : public Patch
	{
	public:
		std::string_view Name() const override { return "engine far touches"; }
		std::string_view Module() const override { return "engine.dll"; }
		std::expected<void, std::string> Apply(const ModuleImage& image) override;
	};
}
