#pragma once

#include "gmx/math/vector.h"
#include "gmx/patching/patch.h"

#include <optional>

// The sun's shadow maps (client/sun_shadows.h) in the game, before each main view. Each cascade is rendered by the
// engine's own shadow depth view (IViewRender::UpdateShadowDepthTexture), as a flashlight's are: the engine draws the
// opaque renderables a cascade needs into them (sun_cascades.h), and GMX's world after the engine's world lists.
// gmx_sunshadow.request beside gmx.dll checks the next frame's maps against traces of the level: each cascade is read
// back and a grid of its texels is traced from the cascade's near plane along the sun, and the depths are compared in
// gmx.log. gmx_sundebug.request holds a debug view for the world's shaders: 1 the sun's visibility only, 2 that tinted
// by cascade, 3 the N.L the sun lights by, 0 off. gmx_sunview.request checks the next view drawn in the visibility
// view: a grid of its pixels is traced from the eye and then towards the sun. gmx_sundir.request puts the sun at its
// elevation and azimuth in degrees, and an empty one gives it back to the map.

namespace gmx::client
{
	class SunShadowsPatch final : public Patch
	{
	public:
		std::string_view Name() const override { return "sun shadows"; }
		std::string_view Module() const override { return "client.dll"; }
		std::expected<void, std::string> Apply(const ModuleImage& image) override;
	};

	/// gpGlobals' curtime. Nullopt until the patch has found it
	std::optional<double> ClientTime();
	/// The way to the sun of the map's env_sun. Nullopt without one. Main thread
	std::optional<math::Vector3d> EnvSunDirection();
}
