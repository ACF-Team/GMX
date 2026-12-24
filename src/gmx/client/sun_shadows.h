#pragma once

#include "gmx/math/vector.h"
#include "gmx/world/sky_light.h"

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>

struct IDirect3DTexture9;

namespace gmx::level
{
	struct Level;
}

// The sun's shadow maps on a GMX level, drawn on Vulkan only: SunCascades orthographic depth maps along the sun, rendered
// before each main view by a pass of the host's, which the level is drawn in depth only (level_renderer.h).
// Each cascade covers a slice of the view by its bounding sphere, so its size doesn't change as the view turns, and its
// centre moves in whole texels along the sun's axes, so its texels stay put in the world. The last one reaches far out
// for the ground's shadows and is drawn again only when the sun turns or the view moves away from it.
// gmx_sun_quality (the shader API's console variable) picks the cascades' resolution, how many are drawn and the taps a
// lookup takes, or no shadows

namespace gmx::client
{
	inline constexpr int SunCascades = 4;
	/// How far up the sun a cascade reaches past its sphere, for what casts into it from above
	inline constexpr double SunCasterReach = 65536.0;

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

	/// The view the cascades are fitted to
	struct SunView
	{
		/// Its eye, in the frame
		math::Vector3d origin;
		math::Vector3d frame;
		/// Pitch, yaw and roll in degrees
		float angles[3] = {};
		/// Its half angles' tangents, across and up
		double tanAcross = 1.0;
		double tanUp = 1.0;
	};

	/// Draws what casts shadows in a cascade's own view into its depth texture. target is a colour target without memory
	using SunPass = std::function<void(const SunCascade& cascade, void* target, void* depth)>;

	/// light_environment's GMX keys
	struct SunKeys
	{
		/// sunfollowsenvsun: the sun goes the way env_sun points, which the Sun Editor turns
		bool followsEnvSun = true;
		/// daycycle: minutes for a whole day, 0 for a sun that stays
		double dayCycle = 0.0;
		/// timeofday: the hour the day cycle starts at
		double timeOfDay = 12.0;
	};

	/// What the shadows of one view have from one frame to the next
	struct SunShadows
	{
		/// In its textures' names, where there's more than one of these
		int id = 0;
		void* dummy = nullptr;
		std::array<void*, SunCascades> depth{};
		/// The depth textures on the device, for reading back
		std::array<IDirect3DTexture9*, SunCascades> deviceDepth{};
		bool made = false;
		bool failed = false;
		/// The resolution those are, and the others made, kept for going back to
		int resolution = 0;
		struct Targets
		{
			void* dummy = nullptr;
			std::array<void*, SunCascades> depth{};
			std::array<IDirect3DTexture9*, SunCascades> deviceDepth{};
			bool made = false;
			bool failed = false;
		};
		std::map<int, Targets> otherTargets;
		bool noSunLogged = false;
		std::optional<math::Vector3d> passEye;
		std::optional<std::array<SunCascade, SunCascades>> cascades;
		/// Counts RenderSunShadows
		int frames = 0;
		/// gmx_sundebug.request's mode
		float debugMode = 0.0f;
		/// The shader API has the cascades to read
		bool bound = false;
		/// gmx_sundir.request's sun, which the map's own gives way to
		std::optional<math::Vector3d> sunOverride;
		/// The level the keys were read for
		const level::Level* keysLevel = nullptr;
		SunKeys keys;
		/// The cascades the quality draws
		int drawn = SunCascades;
		/// This frame's sun, the way its light goes, and how much of its light is left above the horizon
		std::optional<math::Vector3d> sun;
		double sunScale = 1.0;
		/// The view's, in the world
		math::Vector3d eye;
		/// The sun's light now, and the sky's on a map that's lit live
		math::Vector3d sunlight;
		std::optional<world::SkyLight> sky;
		/// The sky's where the view is, a planet's night taken off
		world::SkyLight skyHere;
		/// The day cycle's hour, while there's one
		std::optional<double> sunHour;
		/// The cascades as last drawn, which the textures hold
		std::array<std::optional<SunCascade>, SunCascades> kept;
		/// The eye the last cascade was fitted to
		math::Vector3d farEye;
		/// GroundMeshesMade and frames when it was drawn
		std::uint64_t farGround = 0, farFrame = 0;
		/// The device resets when they were drawn: a reset loses what the textures held
		int keptResets = 0;
	};

	/// Before a main view: the sun's light and its cascades for the draws after it. Without a view nothing reads any, and
	/// without a pass there's the light and no shadows. Main thread
	void RenderSunShadows(SunShadows& shadows, const SunView* view, const SunPass& pass);

	/// Source's AngleVectors with no roll, from a forward axis
	void SunBasis(const math::Vector3d& forward, float angles[3], math::Vector3d& right, math::Vector3d& up);
	/// A view's forward axis from its angles, as AngleVectors gives it
	math::Vector3d ViewForward(const float angles[3]);

	/// While a cascade is rendering, the main view's eye in the frame: the world chooses its detail by it. Main thread
	std::optional<math::Vector3d> SunShadowPassEye();

	/// The sky's light in the last main view, on a map that's lit live (level::Light::live). Main thread
	std::optional<world::SkyLight> CurrentSkyLight();
	/// The light on open ground with it, the sun's too, or 0. Main thread
	math::Vector3f LiveGroundLight();

	/// The cascades the last main view rendered, empty before any. Main thread
	std::optional<std::array<SunCascade, SunCascades>> CurrentSunCascades();
}
