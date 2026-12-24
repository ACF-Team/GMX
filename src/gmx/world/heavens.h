#pragma once

#include "gmx/math/matrix.h"
#include "gmx/math/vector.h"
#include "gmx/world/atmosphere.h"
#include "gmx/world/keyvalue_text.h"

#include <array>
#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// gmx_atmosphere and the entities that go with it: their keys, one list for the map, Lua and the editor, and the Heavens
// (atmosphere.h) a set of them makes

namespace gmx::world
{
	enum class HeavenKind
	{
		Atmosphere,
		Layer,
		Star,
		DayCycle,
		Space,
		Clouds,
	};
	inline constexpr std::array HeavenKinds{HeavenKind::Atmosphere, HeavenKind::Layer, HeavenKind::Star, HeavenKind::DayCycle, HeavenKind::Space,
		HeavenKind::Clouds};

	enum class HeavenKeyType
	{
		Number,
		Whole,
		Flag,
		/// 0 to 255 in a map
		Color,
		Vector,
		/// In HeavenPart::text
		Text,
	};

	struct HeavenKey
	{
		std::string_view name;
		/// Lua's Get and Set go before it
		std::string_view method;
		HeavenKeyType type = HeavenKeyType::Number;
		/// Numbers and flags are in x, colours are 0 to 255
		math::Vector3d usual;
	};

	constexpr std::string_view ClassOf(HeavenKind kind)
	{
		switch (kind)
		{
		case HeavenKind::Atmosphere:
			return "gmx_atmosphere";
		case HeavenKind::Layer:
			return "gmx_atmosphere_layer";
		case HeavenKind::Star:
			return "gmx_star";
		case HeavenKind::DayCycle:
			return "gmx_day_cycle";
		case HeavenKind::Space:
			return "gmx_space";
		case HeavenKind::Clouds:
			return "gmx_clouds";
		}
		return {};
	}

	std::span<const HeavenKey> KeysOf(HeavenKind kind);

	/// Where a kind's keys are in KeysOf and in HeavenPart::values
	namespace atmosphere_key
	{
		enum : std::size_t
		{
			Shape,
			Size,
			Radius,
			SideFade,
			SeaLevel,
			KarmanLine,
			Density,
			FallOff,
			Physical,
			Visual,
			LightSpherical,
			LightRadius,
			GasColor,
			Gas,
			HazeColor,
			Haze,
			HazeDark,
			HazeForward,
			HazeBlue,
			HazeFallOff,
			OzoneColor,
			Ozone,
			Count,
		};
	}
	namespace layer_key
	{
		enum : std::size_t
		{
			Low,
			High,
			Blend,
			Share,
			FallOff,
			Added,
			GasColor,
			Gas,
			HazeColor,
			Haze,
			HazeDark,
			OzoneColor,
			Ozone,
			Count,
		};
	}
	namespace star_key
	{
		enum : std::size_t
		{
			On,
			Color,
			Brightness,
			Size,
			Distant,
			Count,
		};
	}
	namespace cycle_key
	{
		enum : std::size_t
		{
			TimeOfDay,
			DayLength,
			Running,
			Count,
		};
	}
	namespace clouds_key
	{
		enum : std::size_t
		{
			Cover,
			Kind,
			Base,
			Thickness,
			Size,
			Density,
			Darkness,
			Edges,
			Color,
			Wind,
			Seed,
			Count,
		};
	}
	namespace space_key
	{
		enum : std::size_t
		{
			Stars,
			Color,
			Texture,
			Count,
		};
	}

	/// One of the entities, as it is now
	struct HeavenPart
	{
		HeavenKind kind = HeavenKind::Atmosphere;
		int id = 0;
		/// The entity it's parented to, 0 for none
		int parent = 0;
		math::Matrix3x4d place = math::Matrix3x4d::Identity();
		math::Vector3d velocity;
		math::Vector3d spin;
		std::array<math::Vector3d, atmosphere_key::Count> values{};
		std::string text;
		/// A day cycle: the star it moves, 0 for the first, and when its time of day was what the key says
		int star = 0;
		double since = 0.0;
	};

	/// With its keys as they are when nothing's set
	HeavenPart UsualPart(HeavenKind kind);

	/// 0 to 24. now is in seconds, as since
	double HourOf(const HeavenPart& cycle, double now);

	/// sun: the light_environment's, for when there's no gmx_star. outside: the map's multiplier on physenv's air density
	Heavens MakeHeavens(std::span<const HeavenPart> parts, const std::optional<Star>& sun, double now, double outside);

	/// Those in a map's entities. light_environment's daycycle and timeofday are a day cycle where there's no gmx_day_cycle
	std::vector<HeavenPart> PartsOfMap(std::span<const KeyValues> entities);
	/// light_environment as a star
	std::optional<Star> SunOfMap(std::span<const KeyValues> entities);
	/// worldspawn's airdensity key, the multiplier outside of atmospheres
	double OutsideAirOfMap(std::span<const KeyValues> entities);

	/// All of it from a map's entities, for a program without the game's. now is in seconds, for the day cycle, or it's
	/// stopped at hour
	Heavens MapHeavens(std::span<const KeyValues> entities, double now, std::optional<double> hour = std::nullopt);

	/// Units in a metre where nothing says otherwise: a unit is 3/4 of an inch
	inline constexpr double UsualUnitsPerMetre = 1.0 / 0.01905;
}
