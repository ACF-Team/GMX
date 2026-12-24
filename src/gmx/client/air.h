#pragma once

#include "gmx/math/vector.h"
#include "gmx/world/land_bend.h"
#include "gmx/world/sky_light.h"

#include <optional>

// The host's atmospheres in a view: the shader API draws their haze and sky, and what's lit goes by the light they let
// through and give. The eye gets used to the dark: all the heavens' light is brighter the less of it there is, so dusk
// is dim and not black. A map's own lamps aren't

namespace gmx::client
{
	struct AirLit
	{
		/// The way to the star that lights the view most
		math::Vector3d toStar;
		/// Its light where the ground is, as it gets through the air. 0 when it's set
		math::Vector3d starlight;
		world::SkyLight sky;
		/// What share of the sun's and the sky's light is what a planet seen from high up has by day. The shaders take the night
		/// off it place by place
		double planetSun = 0.0, planetSky = 0.0;
		/// The sky's with the night at the eye taken off
		world::SkyLight skyHere;
	};

	/// Whether the host has any air or space to draw. Main thread
	bool HasAir();
	/// Before a view: the draws after it have the air in front of them, until EndAir. eye is in the frame. Main thread
	void BeginAir(const math::Vector3d& eye, const math::Vector3d& frame);
	void EndAir();
	/// The sky in the render context's view, behind everything and in place of any other. False when there's none to draw
	bool DrawAirSky();
	/// The clouds in that view, over all that's drawn already. Before what's see-through. False without any
	bool DrawClouds();

	/// The light in the last view that had any air. Nullopt without air
	std::optional<AirLit> CurrentAirLight();
	/// How the last view's land is bent. Nullopt for flat
	std::optional<world::LandBend> CurrentLandBend();
}
