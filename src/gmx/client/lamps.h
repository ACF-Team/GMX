#pragma once

#include "gmx/level/level.h"
#include "gmx/math/vector.h"

#include <cstdint>
#include <memory>
#include <optional>

// The light of a map's lamp posts, which are among its foliage: maps/<map>_lamps.txt says which models they are and what they
// give (world/lamp_light.h). gmx_shaderapi keeps a map of it from above for the world's shaders

namespace gmx::client
{
	class Lamps
	{
	public:
		/// Null for a map without any. Main thread
		static std::unique_ptr<Lamps> Of(const level::Level& level);
		~Lamps();
		Lamps(const Lamps&) = delete;
		Lamps& operator=(const Lamps&) = delete;

		/// What's drawn while it's there is lit by them. unit is how high one is, one ahead, over the view's height. frameCount
		/// goes up every frame, and water's views only see the light there is
		class Lighting
		{
		public:
			Lighting(Lamps* lamps, const math::Vector3d& eye, const math::Vector3d& frame, float unit, std::uint64_t frameCount, bool water);
			~Lighting();
			Lighting(const Lighting&) = delete;
			Lighting& operator=(const Lighting&) = delete;

		private:
			bool set_ = false;
		};

	private:
		Lamps() = default;
		/// The view their light is kept around, and when it was last drawn
		math::Vector3d eye_{};
		std::optional<std::uint64_t> seen_;
	};
}
