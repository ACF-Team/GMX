#pragma once

#include "gmx/math/vector.h"
#include "gmx/patching/patch.h"
#include "gmx/world/sky_light.h"

#include <array>
#include <optional>

// The sun's shadow maps on a GMX level, drawn on Vulkan only: SunCascades orthographic depth maps along the sun, rendered
// before each main view by the engine's own shadow depth view (IViewRender::UpdateShadowDepthTexture), as a flashlight's
// are. The engine draws the opaque renderables into them, GMX's world draws itself depth only (level_renderer.h).
// Each cascade covers a slice of the view by its bounding sphere, so its size doesn't change as the view turns, and its
// centre moves in whole texels along the sun's axes, so its texels stay put in the world. The last one reaches far out
// for the ground's shadows and is drawn again only when the sun turns or the view moves away from it.
// gmx_sunshadow.request beside gmx.dll checks the next frame's maps against traces of the level: each cascade is read
// back and a grid of its texels is traced from the cascade's near plane along the sun, and the depths are compared in
// gmx.log. gmx_sundebug.request holds a debug view for the world's shaders: 1 the sun's visibility only, 2 that tinted
// by cascade, 3 the N.L the sun lights by, 0 off. gmx_sunview.request checks the next view drawn in the visibility
// view: a grid of its pixels is traced from the eye and then towards the sun. gmx_sundir.request puts the sun at its
// elevation and azimuth in degrees, and an empty one gives it back to the map.
// gmx_sun_quality (the shader API's console variable) picks the cascades' resolution, how many are drawn and the taps a
// lookup takes, or no shadows

namespace gmx::client
{
	inline constexpr int SunCascades = 4;

	struct SunCascade
	{
		/// The shadow view's eye, in the world, and its axes: forward along the sun
		math::Vector3d origin;
		math::Vector3d forward;
		math::Vector3d right;
		math::Vector3d up;
		/// Half the square's side, in units
		double extent = 0.0;
		double zNear = 0.0;
		double zFar = 0.0;
		/// The slice of the main view it covers, along its forward axis
		double sliceNear = 0.0;
		double sliceFar = 0.0;
		/// Its texels a side, and one's size in units
		int resolution = 0;
		double texel = 0.0;
	};

	class SunShadowsPatch final : public Patch
	{
	public:
		std::string_view Name() const override { return "sun shadows"; }
		std::string_view Module() const override { return "client.dll"; }
		std::expected<void, std::string> Apply(const ModuleImage& image) override;
	};

	/// While a cascade is rendering, the main view's eye in the frame: the world chooses its detail by it. Main thread
	std::optional<math::Vector3d> SunShadowPassEye();

	/// The sky's light in the last main view, on a map that's lit live (level::Light::live). Main thread
	std::optional<world::SkyLight> CurrentSkyLight();
	/// The light on open ground with it, the sun's too, or 0. Main thread
	math::Vector3f LiveGroundLight();

	/// The cascades the last main view rendered, empty before any. Main thread
	std::optional<std::array<SunCascade, SunCascades>> CurrentSunCascades();
}
