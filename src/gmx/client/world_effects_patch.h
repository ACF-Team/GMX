#pragma once

#include "gmx/client/world_effects.h"
#include "gmx/patching/patch.h"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

// What the engine puts on the world's surfaces, and on a GMX map has no BSP surfaces for: decals shot at the world entity
// (IVEfx DecalShoot, DecalColorShoot, PlayerDecalShoot), the shadows and flashlights IShadowMgr projects, and the
// dynamic lights. Kept here, in world space, for the level renderer to draw over the map's own surfaces.
// The engine still gets every call

namespace gmx::client
{
	/// The decals shot at the world since the last call. Main thread
	std::vector<WorldDecal> TakeWorldDecals();
	/// How many times r_cleardecals has run
	std::uint64_t WorldDecalClears();

	/// By handle. Main thread
	const std::unordered_map<std::uint16_t, WorldShadow>& WorldShadows();

	/// The engine's for a shadow. Null when it can't be asked
	const ShadowInfo* ShadowInfoOf(std::uint16_t handle);

	/// Puts a flashlight on the render context as the engine does before drawing what it lights. False when it can't
	bool SetFlashlightRenderState(std::uint16_t handle);

	/// The active dynamic lights that light the world. Main thread
	std::vector<WorldLight> ActiveWorldLights();

	class WorldEffectsPatch final : public Patch
	{
	public:
		std::string_view Name() const override { return "decals, shadows and lights on the world"; }
		std::string_view Module() const override { return "engine.dll"; }
		std::expected<void, std::string> Apply(const ModuleImage& image) override;
	};
}
