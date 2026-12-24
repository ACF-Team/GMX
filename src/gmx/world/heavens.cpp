#include "gmx/world/heavens.h"

#include "gmx/math/transform.h"
#include "gmx/world/sun_path.h"

#include <algorithm>
#include <cmath>

namespace gmx::world
{
	namespace
	{
		constexpr math::Vector3d White{255.0, 255.0, 255.0};
		/// Earth's gas and ozone, brightest at 255
		constexpr math::Vector3d GasBlue{56.0, 112.0, 255.0}, OzoneOrange{255.0, 184.0, 1.0};

		constexpr math::Vector3d One(double value)
		{
			return {value, 0.0, 0.0};
		}

		constexpr auto Number = HeavenKeyType::Number, Whole = HeavenKeyType::Whole, Flag = HeavenKeyType::Flag, Color = HeavenKeyType::Color,
					   Vector = HeavenKeyType::Vector;

		constexpr std::array<HeavenKey, atmosphere_key::Count> AtmosphereKeys{{
			{"shape", "Shape", Whole, One(0.0)},
			{"size", "Size", Vector, {8192.0, 8192.0, 8192.0}},
			{"radius", "Radius", Number, One(4096.0)},
			{"sidefade", "SideFade", Number, One(0.0)},
			{"sealevel", "SeaLevel", Number, One(0.0)},
			{"karmanline", "KarmanLine", Number, One(0.0)},
			{"density", "Density", Number, One(UsualAirDensity)},
			{"falloff", "FallOff", Number, One(0.0)},
			{"physical", "Physical", Flag, One(0.0)},
			{"visual", "Visual", Flag, One(1.0)},
			{"lightspherical", "LightSpherical", Flag, One(1.0)},
			{"lightradius", "LightRadius", Number, One(0.0)},
			{"gascolor", "GasColor", Color, GasBlue},
			{"gas", "Gas", Number, One(1.0)},
			{"hazecolor", "HazeColor", Color, White},
			{"haze", "Haze", Number, One(1.0)},
			{"hazedark", "HazeDark", Number, One(1.0)},
			{"hazeforward", "HazeForward", Number, One(0.8)},
			{"hazeblue", "HazeBlue", Number, One(0.0)},
			{"hazefalloff", "HazeFallOff", Number, One(0.0)},
			{"ozonecolor", "OzoneColor", Color, OzoneOrange},
			{"ozone", "Ozone", Number, One(1.0)},
		}};

		constexpr std::array<HeavenKey, layer_key::Count> LayerKeys{{
			{"low", "Low", Number, One(0.0)},
			{"high", "High", Number, One(0.0)},
			{"blend", "Blend", Number, One(0.0)},
			{"share", "Share", Number, One(-1.0)},
			{"falloff", "FallOff", Number, One(0.0)},
			{"added", "Added", Number, One(0.0)},
			{"gascolor", "GasColor", Color, GasBlue},
			{"gas", "Gas", Number, One(0.0)},
			{"hazecolor", "HazeColor", Color, White},
			{"haze", "Haze", Number, One(0.0)},
			{"hazedark", "HazeDark", Number, One(1.0)},
			{"ozonecolor", "OzoneColor", Color, OzoneOrange},
			{"ozone", "Ozone", Number, One(0.0)},
		}};

		constexpr std::array<HeavenKey, star_key::Count> StarKeys{{
			{"on", "On", Flag, One(1.0)},
			{"starcolor", "StarColor", Color, White},
			{"brightness", "Brightness", Number, One(200.0)},
			{"starsize", "StarSize", Number, One(0.53)},
			{"distant", "Distant", Flag, One(1.0)},
		}};

		constexpr std::array<HeavenKey, cycle_key::Count> CycleKeys{{
			{"timeofday", "TimeOfDay", Number, One(12.0)},
			{"daylength", "DayLength", Number, One(24.0)},
			{"running", "Running", Flag, One(1.0)},
		}};

		constexpr std::array<HeavenKey, clouds_key::Count> CloudsKeys{{
			{"cover", "Cover", Number, One(0.5)},
			{"kind", "Kind", Number, One(1.0)},
			{"base", "Base", Number, One(0.0)},
			{"thickness", "Thickness", Number, One(0.0)},
			{"size", "Size", Number, One(0.0)},
			{"density", "Density", Number, One(1.0)},
			{"darkness", "Darkness", Number, One(0.0)},
			{"edges", "Edges", Number, One(0.5)},
			{"cloudcolor", "CloudColor", Color, White},
			{"wind", "Wind", Vector, {}},
			{"seed", "Seed", Whole, One(0.0)},
		}};

		constexpr std::array<HeavenKey, space_key::Count> SpaceKeys{{
			{"stars", "Stars", Number, One(1.0)},
			{"spacecolor", "SpaceColor", Color, {}},
			{"skytexture", "SkyTexture", HeavenKeyType::Text, {}},
		}};

		/// Earth's top and radius in metres. What isn't set goes by the top as Earth's does
		constexpr double EarthTop = 100000.0, EarthRadius = 6360000.0;
		/// Of the top
		constexpr double OzoneLow = 0.12, OzoneHigh = 0.5, OzoneBlend = 0.2;
		/// Clouds that go by the top, and how much light they take from their underside to their top
		constexpr double CloudBase = 0.012, CloudThickness = 0.022, CloudWidth = 0.02, CloudTakes = 55.0;
		/// How much of a box or an island its sides fade over, and of a layer its edges
		constexpr double UsualSideFade = 0.25, UsualBlend = 0.25;

		/// Earth's makeup by its brightest channel, for a metre
		constexpr double EarthGas = 32.66e-6, EarthHaze = 3.996e-6, EarthHazeTaken = 4.40e-6, EarthOzone = 2.405e-6;

		/// A part's keys. What isn't a number is as if it wasn't set
		struct Keys
		{
			const HeavenPart& part;

			math::Vector3d Three(std::size_t key) const
			{
				const auto& value = part.values[key];
				return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z) ? value : KeysOf(part.kind)[key].usual;
			}
			double One(std::size_t key) const { return Three(key).x; }
			double Amount(std::size_t key) const { return std::max(One(key), 0.0); }
			bool On(std::size_t key) const { return One(key) != 0.0; }
			/// usual for 0
			double Or(std::size_t key, double usual) const
			{
				double value = One(key);
				return value > 0.0 ? value : usual;
			}
			/// 0 to 1, times its amount
			math::Vector3d Tint(std::size_t color, std::size_t amount) const { return Three(color) * (Amount(amount) / 255.0); }
		};

		Atmosphere AtmosphereOf(const HeavenPart& part)
		{
			using namespace atmosphere_key;
			Keys keys{part};
			Atmosphere air;
			air.id = part.id;
			air.place = part.place;
			air.velocity = part.velocity;
			air.spin = part.spin;
			air.shape = static_cast<AirShape>(static_cast<int>(std::clamp(keys.One(Shape), 0.0, 3.0)));
			air.seaLevel = keys.One(SeaLevel);
			if (air.shape == AirShape::Planet && air.seaLevel <= 0.0)
				air.seaLevel = EarthRadius * UsualUnitsPerMetre;

			double top = EarthTop * UsualUnitsPerMetre, side = 0.0;
			if (air.shape == AirShape::Box)
			{
				auto half = keys.Three(Size) * 0.5;
				air.extents = {std::abs(half.x), std::abs(half.y), std::abs(half.z)};
				side = std::min({air.extents.x, air.extents.y, air.extents.z});
				top = air.extents.z - air.seaLevel;
			}
			else if (air.shape == AirShape::Island)
			{
				side = keys.Amount(Radius);
				air.extents = {side, side, side};
				top = side - air.seaLevel;
			}
			else if (air.shape == AirShape::Planet)
				top = air.seaLevel * (EarthTop / EarthRadius);
			air.sideFade = keys.Or(SideFade, side * UsualSideFade);
			air.top = keys.Or(KarmanLine, std::max(top, 0.0));

			const double metre = air.top / EarthTop;
			const auto earth = EarthAtmosphere(metre);
			air.density = keys.Amount(Density);
			air.falloff = keys.Or(FallOff, earth.falloff);
			air.hazeFalloff = keys.Or(HazeFallOff, earth.hazeFalloff);
			air.physical = keys.On(Physical);
			air.visual = keys.On(Visual);
			air.lightSpherical = keys.On(LightSpherical);
			air.lightRadius = keys.Or(LightRadius, air.shape == AirShape::Planet ? air.seaLevel : earth.lightRadius);
			if (metre <= 0.0)
				return air;

			air.makeup.gas = keys.Tint(GasColor, Gas) * (EarthGas / metre);
			air.makeup.haze = keys.Tint(HazeColor, Haze) * (EarthHaze / metre);
			air.makeup.hazeTaken = math::Vector3d{1.0, 1.0, 1.0} * (keys.Amount(Haze) * keys.Amount(HazeDark) * EarthHazeTaken / metre);
			air.makeup.hazeForward = std::clamp(keys.One(HazeForward), -0.99, 0.99);
			air.makeup.hazeBlue = std::clamp(keys.One(HazeBlue), -1.0, 1.0);
			if (keys.Amount(Ozone) > 0.0)
			{
				AirLayer ozone;
				ozone.low = OzoneLow * air.top;
				ozone.high = OzoneHigh * air.top;
				ozone.blend = OzoneBlend * air.top;
				ozone.makeup.taken = keys.Tint(OzoneColor, Ozone) * (EarthOzone * EarthOzoneShare / metre);
				air.layers.push_back(ozone);
			}
			return air;
		}

		AirLayer LayerOf(const HeavenPart& part, const Atmosphere& air)
		{
			using namespace layer_key;
			Keys keys{part};
			AirLayer layer;
			layer.low = keys.One(Low);
			layer.high = keys.One(High);
			// up to the end of the air
			if (layer.high == 0.0)
				layer.high = std::max(air.top, layer.low);
			layer.blend = keys.Or(Blend, std::abs(layer.high - layer.low) * UsualBlend);
			if (keys.One(Share) >= 0.0)
				layer.share = keys.One(Share);
			if (keys.One(FallOff) > 0.0)
				layer.falloff = keys.One(FallOff);
			layer.added = keys.One(Added);
			const double metre = air.top / EarthTop;
			if (metre <= 0.0)
				return layer;

			layer.makeup.gas = keys.Tint(GasColor, Gas) * (EarthGas / metre);
			layer.makeup.haze = keys.Tint(HazeColor, Haze) * (EarthHaze / metre);
			layer.makeup.hazeTaken = math::Vector3d{1.0, 1.0, 1.0} * (keys.Amount(Haze) * keys.Amount(HazeDark) * EarthHazeTaken / metre);
			layer.makeup.hazeForward = air.makeup.hazeForward;
			layer.makeup.taken = keys.Tint(OzoneColor, Ozone) * (EarthOzone * EarthOzoneShare / metre);
			return layer;
		}

		CloudLayer CloudsOf(const HeavenPart& part, const Atmosphere& air, double now)
		{
			using namespace clouds_key;
			Keys keys{part};
			CloudLayer clouds;
			clouds.id = part.id;
			clouds.base = keys.Or(Base, air.top * CloudBase);
			clouds.thickness = keys.Or(Thickness, air.top * CloudThickness);
			clouds.size = keys.Or(Size, air.top * CloudWidth);
			clouds.cover = std::clamp(keys.One(Cover), 0.0, 1.0);
			clouds.kind = std::clamp(keys.One(Kind), 0.0, 1.0);
			clouds.taken = clouds.thickness > 0.0 ? keys.Amount(Density) * CloudTakes / clouds.thickness : 0.0;
			clouds.dark = std::clamp(keys.One(Darkness), 0.0, 1.0);
			clouds.torn = std::clamp(keys.One(Edges), 0.0, 1.0);
			clouds.color = keys.Three(clouds_key::Color) / 255.0;
			clouds.drift = keys.Three(Wind) * now;
			clouds.seed = static_cast<int>(std::clamp(keys.One(Seed), 0.0, 1e6));
			return clouds;
		}

		/// As vrad makes light of _light, over 255
		math::Vector3d LightOf(const math::Vector3d& color, double brightness)
		{
			math::Vector3d light;
			for (std::size_t i = 0; i < 3; ++i)
				light[i] = std::pow(std::clamp(color[i], 0.0, 255.0) / 255.0, 2.2) * brightness / 255.0;
			return light;
		}

		Star StarOf(const HeavenPart& part)
		{
			Keys keys{part};
			Star star;
			star.id = part.id;
			// it shines the way it points
			star.direction = -part.place.Column(0);
			if (!keys.On(star_key::Distant))
				star.position = part.place.Origin();
			star.light = LightOf(keys.Three(star_key::Color), keys.Amount(star_key::Brightness));
			star.size = math::DegToRad(std::clamp(keys.One(star_key::Size), 0.0, 180.0)) * 0.5;
			return star;
		}

		Space SpaceOf(const HeavenPart& part)
		{
			Keys keys{part};
			Space space;
			space.stars = keys.Amount(space_key::Stars);
			space.place = part.place;
			space.color = keys.Three(space_key::Color) / 255.0;
			space.texture = part.text;
			return space;
		}

		/// A key's numbers, none for the ones it hasn't got
		math::Vector3d ThreeOf(const KeyValues& entity, std::string_view key)
		{
			auto numbers = NumbersIn(entity.Get(key).value_or(""));
			numbers.resize(3);
			return {numbers[0], numbers[1], numbers[2]};
		}
	}

	std::string_view ClassOf(HeavenKind kind)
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

	std::span<const HeavenKey> KeysOf(HeavenKind kind)
	{
		switch (kind)
		{
		case HeavenKind::Atmosphere:
			return AtmosphereKeys;
		case HeavenKind::Layer:
			return LayerKeys;
		case HeavenKind::Star:
			return StarKeys;
		case HeavenKind::DayCycle:
			return CycleKeys;
		case HeavenKind::Space:
			return SpaceKeys;
		case HeavenKind::Clouds:
			return CloudsKeys;
		}
		return {};
	}

	HeavenPart UsualPart(HeavenKind kind)
	{
		HeavenPart part;
		part.kind = kind;
		auto keys = KeysOf(kind);
		for (std::size_t i = 0; i < keys.size(); ++i)
			part.values[i] = keys[i].usual;
		return part;
	}

	double HourOf(const HeavenPart& cycle, double now)
	{
		Keys keys{cycle};
		double hour = keys.One(cycle_key::TimeOfDay), minutes = keys.One(cycle_key::DayLength);
		if (keys.On(cycle_key::Running) && minutes > 0.0)
			hour += (now - cycle.since) / (minutes * 60.0) * 24.0;
		hour = std::fmod(hour, 24.0);
		return hour < 0.0 ? hour + 24.0 : hour;
	}

	Heavens MakeHeavens(std::span<const HeavenPart> parts, const std::optional<Star>& sun, double now, double outside)
	{
		Heavens heavens;
		heavens.outside = std::isfinite(outside) ? outside : 1.0;
		bool star = false;
		for (const auto& part : parts)
		{
			if (part.kind == HeavenKind::Atmosphere)
				heavens.atmospheres.push_back(AtmosphereOf(part));
			else if (part.kind == HeavenKind::Space && !heavens.space)
				heavens.space = SpaceOf(part);
			else if (part.kind == HeavenKind::Star)
			{
				star = true;
				if (Keys{part}.On(star_key::On))
					heavens.stars.push_back(StarOf(part));
			}
		}
		if (!star && sun)
			heavens.stars.push_back(*sun);
		for (const auto& part : parts)
		{
			if ((part.kind == HeavenKind::Layer || part.kind == HeavenKind::Clouds) && !heavens.atmospheres.empty())
			{
				auto air = std::ranges::find(heavens.atmospheres, part.parent, &Atmosphere::id);
				auto& its = air != heavens.atmospheres.end() ? *air : heavens.atmospheres.front();
				if (part.kind == HeavenKind::Layer)
					its.layers.push_back(LayerOf(part, its));
				else
					its.clouds.push_back(CloudsOf(part, its, now));
			}
			else if (part.kind == HeavenKind::DayCycle && !heavens.stars.empty())
			{
				auto moved = part.star ? std::ranges::find(heavens.stars, part.star, &Star::id) : heavens.stars.begin();
				if (moved != heavens.stars.end())
					moved->direction = math::Normalized(DayCycleSun(moved->direction, HourOf(part, now)));
			}
		}
		return heavens;
	}

	std::vector<HeavenPart> PartsOfMap(std::span<const KeyValues> entities)
	{
		auto idOf = [&](std::string_view name) {
			for (std::size_t i = 0; i < entities.size() && !name.empty(); ++i)
			{
				if (entities[i].Get("targetname") == name)
					return static_cast<int>(i) + 1;
			}
			return 0;
		};
		std::vector<HeavenPart> parts;
		std::optional<HeavenPart> lightCycle;
		bool cycle = false;
		for (std::size_t i = 0; i < entities.size(); ++i)
		{
			const auto& entity = entities[i];
			auto name = entity.Get("classname").value_or("");
			if (name == "light_environment" && !lightCycle && entity.Number("daycycle").value_or(0.0) > 0.0)
			{
				lightCycle = UsualPart(HeavenKind::DayCycle);
				lightCycle->id = static_cast<int>(i) + 1;
				lightCycle->values[cycle_key::DayLength].x = *entity.Number("daycycle");
				lightCycle->values[cycle_key::TimeOfDay].x = entity.Number("timeofday").value_or(12.0);
			}
			auto kind = std::ranges::find(HeavenKinds, name, ClassOf);
			if (kind == HeavenKinds.end())
				continue;
			cycle |= *kind == HeavenKind::DayCycle;
			auto part = UsualPart(*kind);
			part.id = static_cast<int>(i) + 1;
			part.parent = idOf(entity.Get("parentname").value_or(""));
			part.star = idOf(entity.Get("star").value_or(""));
			auto angles = ThreeOf(entity, "angles").ToFloat();
			part.place = math::AngleMatrix({angles.x, angles.y, angles.z}, ThreeOf(entity, "origin"));
			auto keys = KeysOf(*kind);
			for (std::size_t k = 0; k < keys.size(); ++k)
			{
				if (keys[k].type == HeavenKeyType::Text)
					part.text = std::string(entity.Get(keys[k].name).value_or(""));
				else if (entity.Number(keys[k].name))
					part.values[k] = ThreeOf(entity, keys[k].name);
			}
			parts.push_back(part);
		}
		if (lightCycle && !cycle)
			parts.push_back(*lightCycle);
		return parts;
	}

	std::optional<Star> SunOfMap(std::span<const KeyValues> entities)
	{
		for (const auto& entity : entities)
		{
			if (entity.Get("classname") != "light_environment")
				continue;
			// pitch is down where it's negative, and stands before the angles' (vrad's SetupLightNormalFromProps)
			auto angles = ThreeOf(entity, "angles");
			double pitch = entity.Number("pitch").value_or(0.0);
			if (pitch == 0.0)
				pitch = angles.x;
			double p = math::DegToRad(pitch), yaw = math::DegToRad(angles.y);
			Star star;
			star.direction = -math::Vector3d{std::cos(p) * std::cos(yaw), std::cos(p) * std::sin(yaw), std::sin(p)};
			auto light = NumbersIn(entity.Get("_light").value_or("255 255 255 200"));
			light.resize(4);
			star.light = LightOf({light[0], light[1], light[2]}, light[3]);
			// degrees across, Earth's sun without any
			if (double across = entity.Number("SunSpreadAngle").value_or(0.0); across > 0.0)
				star.size = math::DegToRad(std::min(across, 90.0)) * 0.5;
			return star;
		}
		return std::nullopt;
	}

	double OutsideAirOfMap(std::span<const KeyValues> entities)
	{
		for (const auto& entity : entities)
		{
			if (entity.Get("classname") == "worldspawn")
				return entity.Number("airdensity").value_or(1.0);
		}
		return 1.0;
	}

	Heavens MapHeavens(std::span<const KeyValues> entities, double now, std::optional<double> hour)
	{
		auto parts = PartsOfMap(entities);
		if (hour)
		{
			if (std::ranges::find(parts, HeavenKind::DayCycle, &HeavenPart::kind) == parts.end())
				parts.push_back(UsualPart(HeavenKind::DayCycle));
			for (auto& part : parts)
			{
				if (part.kind != HeavenKind::DayCycle)
					continue;
				part.values[cycle_key::TimeOfDay].x = *hour;
				part.values[cycle_key::Running].x = 0.0;
			}
		}
		return MakeHeavens(parts, SunOfMap(entities), now, OutsideAirOfMap(entities));
	}
}
