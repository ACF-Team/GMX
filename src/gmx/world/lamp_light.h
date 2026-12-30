#pragma once

#include <array>
#include <string>
#include <string_view>
#include <vector>

// What light a map's lamp posts give. They're foliage, and maps/<map>_lamps.txt says which of its models are lamps:
//	"lamps"
//	{
//		"lamp"
//		{
//			"model"       "models/x/lamp.mdl"
//			"color"       "255 230 199"
//			"brightness"  "1"           on the ground right under it, 1 for as bright as something white can be
//			"distance"    "1600"        how far along the ground it reaches, in units
//			"offset"      "120 0 490"   from the model's foot to its lamp
//			"back"        "0.35"        how much light goes behind the post, 1 for as much as to the front, where its x axis is
//			"size"        "24"          how big its lamp is, in units
//			"above"       "0.2"         how much of it shows from above, 1 for all
//			"group"       "city_lights" the named value (lua/values.h) that says how many of them are lit. Always all without one
//		}
//	}

namespace gmx::world
{
	struct LampLight
	{
		/// Lower case with forward slashes
		std::string model;
		/// Linear
		std::array<float, 3> colour{1.0f, 1.0f, 1.0f};
		float brightness = 1.0f;
		float distance = 1024.0f;
		std::array<float, 3> offset{0.0f, 0.0f, 256.0f};
		float back = 1.0f;
		float size = 24.0f;
		float above = 1.0f;
		std::string group;
	};

	std::vector<LampLight> ReadLampLights(std::string_view text);

	/// How bright flat ground is that far to the front and to the side of a lamp that high, 1 right under it. Street lamps throw
	/// most of their light out to the sides, so it falls slowly at first. lamps.frag's Pool
	float LampPool(float ahead, float aside, float high, float distance, float back);

	/// All the light on the ground, LampPool over its area, and how much of it would be on walls facing the lamp
	struct LampFlux
	{
		float ground = 0.0f;
		float walls = 0.0f;
	};
	LampFlux FluxOf(float high, float distance, float back);
}
