#pragma once

#include "gmx/math/matrix.h"
#include "gmx/math/vector.h"

#include <optional>
#include <string>
#include <vector>

// Atmospheres as the gmx_atmosphere entities and those that go with them describe them. What draws them, what slows
// things down in them and what Lua asks all go by this. Lengths are in units, and heights are from sea level

namespace gmx::world
{
	enum class AirShape
	{
		/// Everywhere, up from sea level
		Flat,
		/// Within a box around it
		Box,
		/// Within a sphere around it, over a flat world
		Island,
		/// Around a sphere, up is away from its middle
		Planet,
	};

	/// What's in the air, at sea level. Shares of light for each unit it goes, red, green and blue
	struct AirMakeup
	{
		/// Scattered by the gas itself, all ways
		math::Vector3d gas;
		/// Scattered by haze, mostly on ahead
		math::Vector3d haze;
		/// Swallowed by haze
		math::Vector3d hazeTaken;
		/// Swallowed by gas that's only up high, as ozone, at its thickest
		math::Vector3d taken;
		/// How far on ahead haze scatters, -1 to 1
		double hazeForward = 0.8;
		/// How much further on ahead it scatters blue than red, half of it to each
		double hazeBlue = 0.0;
	};

	/// One change to the air between two heights
	struct AirLayer
	{
		double low = 0.0;
		double high = 0.0;
		/// How far it fades in and out at both, half of it to each side
		double blend = 0.0;
		/// The air's share of what it is at sea level, at low. The curve goes through those of all layers. None to leave it
		std::optional<double> share;
		/// How much higher it's down to 1 / e there, which way the curve goes through share. None for a smooth way through
		std::optional<double> falloff;
		/// Air on top of that, as a share of sea level's
		double added = 0.0;
		/// On top of the atmosphere's own
		AirMakeup makeup;
	};

	/// Clouds all around, between two heights
	struct CloudLayer
	{
		int id = 0;
		double base = 0.0;
		double thickness = 0.0;
		/// How wide a cloud is
		double size = 0.0;
		/// How much of the sky has them, 0 to 1
		double cover = 0.0;
		/// From flat to heaped, 0 to 1
		double kind = 0.0;
		/// How much light a unit of it takes, where it's thickest, and what share of that it swallows
		double taken = 0.0;
		double dark = 0.0;
		/// How torn their edges are, 0 to 1
		double torn = 0.0;
		math::Vector3d color{1.0, 1.0, 1.0};
		/// How far the wind has taken them, in the atmosphere's own space. Around a planet by x alone
		math::Vector3d drift;
		int seed = 0;
	};

	struct Atmosphere
	{
		/// The entity's, 0 for none
		int id = 0;
		/// From its own space to the world, where it is now
		math::Matrix3x4d place = math::Matrix3x4d::Identity();
		/// How it moves, and how it turns around its middle in radians a second
		math::Vector3d velocity;
		math::Vector3d spin;

		AirShape shape = AirShape::Flat;
		/// Half a box's size, or an island's radius in x
		math::Vector3d extents;
		/// How far inside its sides a box or an island fades out. 0 for a wall
		double sideFade = 0.0;
		/// From its middle to the sea, a planet's radius
		double seaLevel = 0.0;
		/// Where the air ends
		double top = 0.0;

		/// At sea level, as physenv.GetAirDensity counts it
		double density = 2.0;
		/// How much higher it's down to 1 / e, where no layer says it
		double falloff = 0.0;
		AirMakeup makeup;
		/// The same for haze
		double hazeFalloff = 0.0;
		std::vector<AirLayer> layers;
		std::vector<CloudLayer> clouds;

		bool visual = true;
		/// Whether it slows things down
		bool physical = false;
		/// Lit as if the ground curved, by lightRadius
		bool lightSpherical = true;
		double lightRadius = 0.0;
	};

	/// Where light comes from
	struct Star
	{
		int id = 0;
		/// Toward it, for one that's as good as endlessly far. Else it's at position
		math::Vector3d direction{0.0, 0.0, 1.0};
		std::optional<math::Vector3d> position;
		/// Linear, outside of any air
		math::Vector3d light;
		/// Half of what it takes up of the sky, in radians
		double size = 0.00465;
	};

	/// What's behind all the air
	struct Space
	{
		/// 0 for none
		double stars = 1.0;
		/// Turns the stars
		math::Matrix3x4d place = math::Matrix3x4d::Identity();
		math::Vector3d color;
		/// A skybox's name in place of the usual stars, or nothing
		std::string texture;
	};

	/// All there is at one moment
	struct Heavens
	{
		std::vector<Atmosphere> atmospheres;
		std::vector<Star> stars;
		std::optional<Space> space;
		/// The map's multiplier on physenv's air density, outside of every atmosphere
		double outside = 1.0;
	};

	/// How high the highest star is over the horizon at a place, in degrees. Around a planet that's by the way up there. Nullopt
	/// without any
	std::optional<double> StarHeightAt(const Heavens& heavens, const math::Vector3d& position);

	/// Up from an atmosphere's sea level
	double HeightIn(const Atmosphere& air, const math::Vector3d& position);
	/// How much of a layer there is at a height, 0 to 1: its added air and makeup go by it
	double LayerPartAt(const AirLayer& layer, double height);
	/// How far inside an atmosphere a place is: 1 but where it fades out at its sides and in the last 20th under its top
	double AirCoverAt(const Atmosphere& air, const math::Vector3d& position);
	/// The air's share of what it is at sea level, 0 to 1 with no layer adding any, without what its sides take
	double AirShareAt(const Atmosphere& air, double height);
	/// With its sides
	double AirShareAt(const Atmosphere& air, const math::Vector3d& position);

	/// What slows things down at a place: the thickest air's, by physenv.GetAirDensity's physenv over the usual one. What's
	/// outside comes back as it fades out
	double AirDensityAt(const Heavens& heavens, const math::Vector3d& position, double physenv);
	/// All a thing in the air needs of it
	struct Air
	{
		double density = 0.0;
		math::Vector3d velocity;
		/// How the atmosphere turns, in radians a second
		math::Vector3d spin;
	};
	Air AirAt(const Heavens& heavens, const math::Vector3d& position, double physenv);

	/// How the air moves there, that of the atmosphere whose density counts. Still outside of them
	math::Vector3d AirVelocityAt(const Heavens& heavens, const math::Vector3d& position);

	/// Garry's Mod's own density
	inline constexpr double UsualAirDensity = 2.0;

	/// EarthAtmosphere has its ozone over the whole stratosphere, 38 km: this much of its peak for as much in all
	inline constexpr double EarthOzoneShare = 15.0 / 38.0;

	/// Earth, with the layers of the US Standard Atmosphere, 1976. unitsPerMetre is the map's scale
	Atmosphere EarthAtmosphere(double unitsPerMetre);
}
