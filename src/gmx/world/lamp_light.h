#pragma once

#include "gmxmap.h"

// What light a map's lamps (gmxmap::Light) give the ground under them. The shaders keep a map of it from above, so all of it goes by
// where it falls on level ground

namespace gmx::world
{
	/// As far as any light goes, in units
	inline constexpr float LampReach = 16384.0f;

	/// How a lamp's light falls off and which way it goes, GmxLampKind's
	struct LampShape
	{
		float constant = 1.0f, linear = 0.0f, quadratic = 0.0f;
		/// It doesn't get brighter again further off than this
		float cap = LampReach;
		float fadeFrom = LampReach * 0.8f, fadeTo = LampReach;
		/// Under -1 for one that isn't a spot
		float inner = -2.0f, outer = -2.0f, exponent = 1.0f;
		/// Which way a spot points, to its front and down
		float ahead = 0.0f, down = 1.0f;
		float behind = 1.0f;
	};

	/// One that's scale times as big and high over the ground. It ends where it would show no more
	LampShape ShapeOf(const gmxmap::Light& light, float scale, float high);

	/// How bright level ground is that far to the front and to the side of one, for light of 1. lamps.frag's Shine
	float Shine(const LampShape& shape, float ahead, float aside, float high);

	struct LampFlux
	{
		/// All the light on the ground, Shine over its area
		float ground = 0.0f;
		/// and how much of it would be on walls facing the lamp
		float walls = 0.0f;
		/// How bright it gets
		float most = 0.0f;
	};
	LampFlux FluxOf(const LampShape& shape, float high);
}
