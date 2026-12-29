#pragma once

#include "gmx/patching/patch.h"

// The engine lights a model from the main map: the leaf it's in, that leaf's ambient samples, and the world lights the
// leaf's PVS sees (ComputeStaticLightingForCacheEntry, engine.dll 0x1801df970 in 2026.09.17). A GMX map's stub has none
// of that for its world.
// On a GMX map with baked light (level::Light), a model gets the ambient samples around it (level::Level::AmbientAt) as
// it would a leaf's, and the map's world lights through the engine's own choice of the brightest
// (AddWorldLightToLightingState, 0x1801dd620) with its PVS test off. The engine checks that the sun reaches the model by
// looking for the sky, and a trace through the map that hits nothing finds it (engine::SkyOnMiss)

namespace gmx::client
{
	class ModelLightingPatch final : public Patch
	{
	public:
		std::string_view Name() const override { return "model lighting"; }
		std::string_view Module() const override { return "engine.dll"; }
		std::expected<void, std::string> Apply(const ModuleImage& image) override;
	};

	/// Main thread. Places the GMX map's lights in the client frame, and empties the engine's light cache when they or the
	/// frame change. When allowCacheReset is false and deferral is enabled (RenderView is hooked), both the snapshot swap
	/// and cache reset are deferred to main RenderView where they run with the render thread synchronized
	void UpdateModelLighting(bool allowCacheReset = true);

	/// Called by SunShadowsPatch when RenderView is hooked so FRAME_START defers model lighting updates to main RenderView
	void SetModelLightingDeferCacheReset(bool defer);
}
