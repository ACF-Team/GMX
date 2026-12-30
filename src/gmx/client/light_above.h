#pragma once

#include "gmx/math/vector.h"

#include "shaderapi/gmx_shaderapi.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

// The light of a map's street lamps and glowing walls, which gmx_shaderapi keeps a map of from above for the world's shaders. What
// gives light goes in as lamps (GmxLamp) or walls (GmxGlowWall), wherever it comes from

namespace gmx::client
{
	class LightAbove
	{
	public:
		LightAbove() = default;
		~LightAbove();
		LightAbove(const LightAbove&) = delete;
		LightAbove& operator=(const LightAbove&) = delete;

		struct Lamps
		{
			std::vector<GmxLampKind> kinds;
			std::vector<GmxLamp> lamps;
			std::vector<GmxLampCell> cells;
		};
		void SetLamps(Lamps lamps);

		struct Walls
		{
			GmxGlowWalls walls{};
			/// GmxGlowWalls::first
			std::shared_ptr<const std::vector<unsigned>> first;
		};
		/// All there are. They have to stay on the GPU until they've been left out. changes: where they aren't what they were. lights:
		/// what they glow like
		void SetWalls(std::vector<Walls> walls, std::vector<GmxGlowLight> lights, std::vector<GmxLightChange> changes);

		/// What's drawn while it's there is lit by them. unit is how high one is, one ahead, over the view's height. frameCount
		/// goes up every frame, and water's views only see the light there is
		class Lighting
		{
		public:
			Lighting(LightAbove* light, const math::Vector3d& eye, const math::Vector3d& frame, float unit, std::uint64_t frameCount, bool water);
			~Lighting();
			Lighting(const Lighting&) = delete;
			Lighting& operator=(const Lighting&) = delete;

		private:
			bool set_ = false;
		};

	private:
		bool lamps_ = false;
		std::vector<Walls> walls_;
		std::vector<GmxGlowLight> lights_;
		/// The view the light is kept around, and when it was last drawn
		math::Vector3d eye_{};
		std::optional<std::uint64_t> seen_;
	};
}
