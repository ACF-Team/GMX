#pragma once

#include "gmx/math/vector.h"
#include "gmx/world/atmosphere.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

// What light an atmosphere lets through and gives, for what's lit on the processor. The sky itself and the haze are drawn
// from the same air by the shader API (vkair.cpp)

namespace gmx::world
{
	/// The air at a height, shares of light for each unit it goes
	struct AirAtHeight
	{
		math::Vector3d gas;
		math::Vector3d haze;
		/// All that's scattered or swallowed
		math::Vector3d lost;
		double hazeForward = 0.0;
		double hazeBlue = 0.0;
	};
	AirAtHeight AirMakeupAt(const Atmosphere& air, double height);

	/// The radius the ground curves by for light: a planet's own, or what lightSpherical has it as
	double LightRadiusOf(const Atmosphere& air);

	class AirLight
	{
	public:
		/// The heights the air is kept at: i is at top * (i / (Heights - 1))^2
		static constexpr std::size_t Heights = 256;

		explicit AirLight(const Atmosphere& air);

		/// Different for another makeup, not for another place
		static std::uint64_t VersionOf(const Atmosphere& air);
		std::uint64_t Version() const { return version_; }

		const std::array<AirAtHeight, Heights>& Air() const { return air_; }
		double Top() const { return top_; }
		double Radius() const { return radius_; }

		/// The share of a star's light that comes through to height, with the star up by the sine of its elevation there.
		/// size: half of what it takes up of the sky, for when it's partly set
		math::Vector3d Through(double height, double up, double size = 0.00465) const;
		/// What the sky gives something facing up, over the light the star gives outside the air
		math::Vector3d Sky(double height, double up) const;

		/// What's seen from height along a way, over the light the star gives outside the air
		struct Seen
		{
			math::Vector3d light;
			/// The share of what's behind it that comes through
			math::Vector3d through{1.0, 1.0, 1.0};
			/// On the ground
			bool lands = false;
		};
		/// wayUp: the sine of the way's elevation. toStar: the cosine from it to the star, which is up by the sine of its own
		Seen Look(double height, double wayUp, double toStar, double up) const;

	private:
		AirAtHeight At(double height) const;
		double HorizonAt(double height) const;
		math::Vector3d Lost(double height, double up) const;
		math::Vector3d ThroughKept(double height, double up) const;
		math::Vector3d Again(double height, double up) const;
		void MakeThrough();
		void MakeAgain();

		std::uint64_t version_ = 0;
		double top_ = 0.0;
		double radius_ = 0.0;
		std::array<AirAtHeight, Heights> air_;
		std::vector<math::Vector3d> through_;
		/// Logarithms: dusk goes over many powers of ten
		std::vector<math::Vector3d> again_;
	};
}
