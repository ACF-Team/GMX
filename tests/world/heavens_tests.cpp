#include "gmx/world/heavens.h"

#include "gmx/air/heavens_now.h"
#include "gmx/math/transform.h"

#include <gtest/gtest.h>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <regex>
#include <string>

using namespace gmx;
using math::Vector3d;
using world::HeavenKind;
using world::HeavenPart;

namespace
{
	constexpr double Kilometre = 1000.0 * world::UsualUnitsPerMetre;

	HeavenPart Part(HeavenKind kind, int id)
	{
		auto part = world::UsualPart(kind);
		part.id = id;
		return part;
	}

	world::Heavens Made(std::vector<HeavenPart> parts, double now = 0.0)
	{
		return world::MakeHeavens(parts, std::nullopt, now, 1.0);
	}

	void ExpectSame(const Vector3d& a, const Vector3d& b, double within = 1e-9)
	{
		EXPECT_NEAR(a.x, b.x, within);
		EXPECT_NEAR(a.y, b.y, within);
		EXPECT_NEAR(a.z, b.z, within);
	}

	std::string Fgd()
	{
		std::ifstream file(std::filesystem::path(GMX_SOURCE_DIR) / "src/hammer/gmx.fgd", std::ios::binary);
		return {std::istreambuf_iterator<char>(file), {}};
	}
}

TEST(Heavens, NothingSetIsEarth)
{
	auto heavens = Made({Part(HeavenKind::Atmosphere, 7)});
	ASSERT_EQ(heavens.atmospheres.size(), 1u);
	const auto& air = heavens.atmospheres[0];
	auto earth = world::EarthAtmosphere(world::UsualUnitsPerMetre);
	EXPECT_EQ(air.id, 7);
	EXPECT_NEAR(air.top, earth.top, 1e-3);
	EXPECT_NEAR(air.falloff, earth.falloff, 1e-3);
	EXPECT_NEAR(air.hazeFalloff, earth.hazeFalloff, 1e-3);
	EXPECT_NEAR(air.lightRadius, earth.lightRadius, 1e-1);
	EXPECT_EQ(air.density, 2.0);
	EXPECT_FALSE(air.physical);
	EXPECT_TRUE(air.visual);
	EXPECT_TRUE(air.lightSpherical);
	for (std::size_t i = 0; i < 3; ++i)
	{
		// to a colour's rounding
		EXPECT_NEAR(air.makeup.gas[i] / earth.makeup.gas[i], 1.0, 0.01);
		EXPECT_NEAR(air.makeup.haze[i] / earth.makeup.haze[i], 1.0, 1e-9);
		EXPECT_NEAR(air.makeup.hazeTaken[i] / earth.makeup.hazeTaken[i], 1.0, 1e-9);
	}
	ASSERT_EQ(air.layers.size(), 1u);
	EXPECT_FALSE(air.layers[0].share);
	EXPECT_NEAR(air.layers[0].makeup.taken.y / earth.layers[1].makeup.taken.y, 1.0, 1e-9);
	EXPECT_NEAR(world::AirShareAt(air, 5.5 * Kilometre), 0.5, 0.001);
}

TEST(Heavens, SmallAirIsEarthsMadeSmall)
{
	auto part = Part(HeavenKind::Atmosphere, 1);
	part.values[world::atmosphere_key::KarmanLine].x = 10000.0;
	auto air = Made({part}).atmospheres[0];
	auto earth = world::EarthAtmosphere(world::UsualUnitsPerMetre);
	EXPECT_NEAR(world::AirShareAt(air, 550.0), 0.5, 0.001);
	// as much air straight up
	EXPECT_NEAR(air.makeup.haze.x * air.hazeFalloff, earth.makeup.haze.x * earth.hazeFalloff, 1e-9);
	EXPECT_NEAR(air.lightRadius / air.top, 63.6, 1e-9);

	part.values[world::atmosphere_key::Shape].x = 2.0;
	part.values[world::atmosphere_key::KarmanLine].x = 0.0;
	part.values[world::atmosphere_key::Radius].x = 3000.0;
	air = Made({part}).atmospheres[0];
	EXPECT_EQ(air.shape, world::AirShape::Island);
	EXPECT_EQ(air.top, 3000.0);
	EXPECT_EQ(air.sideFade, 750.0);

	part.values[world::atmosphere_key::Shape].x = 3.0;
	part.values[world::atmosphere_key::SeaLevel].x = 63600.0;
	air = Made({part}).atmospheres[0];
	EXPECT_NEAR(air.top, 1000.0, 1e-9);
	EXPECT_EQ(air.lightRadius, 63600.0);
}

TEST(Heavens, LayersGoToTheirAtmosphere)
{
	auto first = Part(HeavenKind::Atmosphere, 1), second = Part(HeavenKind::Atmosphere, 2);
	auto layer = Part(HeavenKind::Layer, 3), loose = Part(HeavenKind::Layer, 4);
	layer.parent = 2;
	layer.values[world::layer_key::Low].x = 1000.0;
	layer.values[world::layer_key::High].x = 3000.0;
	layer.values[world::layer_key::Share].x = 0.25;
	auto heavens = Made({layer, first, loose, second});
	ASSERT_EQ(heavens.atmospheres[0].layers.size(), 2u);
	ASSERT_EQ(heavens.atmospheres[1].layers.size(), 2u);
	EXPECT_EQ(heavens.atmospheres[1].layers[1].share, 0.25);
	EXPECT_EQ(heavens.atmospheres[1].layers[1].blend, 500.0);
	EXPECT_NEAR(world::AirShareAt(heavens.atmospheres[1], 1000.0), 0.25, 1e-9);
	EXPECT_EQ(heavens.atmospheres[0].layers[1].high, heavens.atmospheres[0].top);
	EXPECT_TRUE(Made({layer}).atmospheres.empty());
}

TEST(Heavens, TheDayCycleMovesItsStar)
{
	auto star = Part(HeavenKind::Star, 5), other = Part(HeavenKind::Star, 6);
	// shining down and to the north from the south, 45 degrees up
	star.place.SetColumn(0, math::Normalized(Vector3d{0.0, 1.0, -1.0}));
	auto cycle = Part(HeavenKind::DayCycle, 7);
	cycle.star = 5;
	cycle.since = 100.0;
	cycle.values[world::cycle_key::DayLength].x = 24.0;
	// an hour a minute
	auto at = [&](double hours) { return Made({other, star, cycle}, 100.0 + (hours - 12.0) * 60.0); };
	ExpectSame(at(12.0).stars[1].direction, math::Normalized(Vector3d{0.0, -1.0, 1.0}));
	ExpectSame(at(6.0).stars[1].direction, {1.0, 0.0, 0.0});
	ExpectSame(at(18.0).stars[1].direction, {-1.0, 0.0, 0.0});
	ExpectSame(at(36.0).stars[1].direction, math::Normalized(Vector3d{0.0, -1.0, 1.0}));
	EXPECT_NEAR(at(0.0).stars[1].direction.z, -std::sqrt(0.5), 1e-9);
	ExpectSame(at(6.0).stars[0].direction, -Vector3d{1.0, 0.0, 0.0});
	cycle.values[world::cycle_key::Running].x = 0.0;
	cycle.values[world::cycle_key::TimeOfDay].x = 6.0;
	ExpectSame(at(20.0).stars[1].direction, {1.0, 0.0, 0.0});
	EXPECT_EQ(world::HourOf(cycle, 1e6), 6.0);
	cycle.values[world::cycle_key::TimeOfDay].x = -1.0;
	EXPECT_EQ(world::HourOf(cycle, 0.0), 23.0);
}

TEST(Heavens, ReadsAMap)
{
	auto entities = world::ParseKeyValueBlocks(R"(
{ "classname" "worldspawn" "airdensity" "0" }
{ "classname" "light_environment" "origin" "0 0 100" "angles" "0 90 0" "pitch" "-45" "_light" "255 255 255 255" "SunSpreadAngle" "2" "daycycle" "24" "timeofday" "6" }
{ "classname" "gmx_atmosphere_layer" "parentname" "air" "low" "100" "share" "0.5" }
{ "classname" "gmx_atmosphere" "targetname" "other" }
{ "classname" "gmx_atmosphere" "targetname" "air" "origin" "10 20 30" "angles" "0 90 0" "physical" "1" "gascolor" "255 0 0" "shape" "1" "size" "200 400 600" }
{ "classname" "gmx_space" "stars" "2.5" "skytexture" "sky_day01_01" }
)");
	auto heavens = world::MapHeavens(entities, 0.0);
	EXPECT_EQ(heavens.outside, 0.0);
	ASSERT_EQ(heavens.atmospheres.size(), 2u);
	const auto& air = heavens.atmospheres[1];
	EXPECT_EQ(air.place.Origin(), (Vector3d{10.0, 20.0, 30.0}));
	EXPECT_EQ(air.extents, (Vector3d{100.0, 200.0, 300.0}));
	EXPECT_TRUE(air.physical);
	EXPECT_GT(air.makeup.gas.x, 0.0);
	EXPECT_EQ(air.makeup.gas.y, 0.0);
	EXPECT_EQ(air.layers.size(), 2u);
	EXPECT_EQ(heavens.space->stars, 2.5);
	EXPECT_EQ(heavens.space->texture, "sky_day01_01");
	ASSERT_EQ(heavens.stars.size(), 1u);
	ExpectSame(heavens.stars[0].light, {1.0, 1.0, 1.0});
	EXPECT_NEAR(heavens.stars[0].size, math::DegToRad(1.0), 1e-12);
	// it shines north, so it's in the south. At 6 it's in the east
	ExpectSame(heavens.stars[0].direction, {1.0, 0.0, 0.0});
	ExpectSame(world::MapHeavens(entities, 0.0, 12.0).stars[0].direction, math::Normalized(Vector3d{0.0, -1.0, 1.0}));
	EXPECT_EQ(world::MapHeavens({}, 0.0).outside, 1.0);
	EXPECT_TRUE(world::MapHeavens({}, 0.0).stars.empty());
}

TEST(Heavens, CloudsGoByTheirAir)
{
	auto high = Part(HeavenKind::Atmosphere, 1), low = Part(HeavenKind::Atmosphere, 2), clouds = Part(HeavenKind::Clouds, 3), set = Part(HeavenKind::Clouds, 4);
	high.values[world::atmosphere_key::KarmanLine].x = 1000.0;
	low.values[world::atmosphere_key::KarmanLine].x = 10.0;
	clouds.parent = 2;
	clouds.values[world::clouds_key::Wind] = {3.0, 0.0, 0.0};
	set.values[world::clouds_key::Base].x = 5.0;
	set.values[world::clouds_key::Cover].x = 7.0;
	auto heavens = Made({high, low, clouds, set}, 2.0);
	ASSERT_EQ(heavens.atmospheres[0].clouds.size(), 1u);
	ASSERT_EQ(heavens.atmospheres[1].clouds.size(), 1u);
	const auto& mine = heavens.atmospheres[0].clouds[0];
	const auto& its = heavens.atmospheres[1].clouds[0];
	EXPECT_EQ(mine.base, 5.0);
	EXPECT_EQ(mine.cover, 1.0);
	EXPECT_NEAR(its.thickness * 100.0, mine.thickness, 1e-9);
	EXPECT_NEAR(its.size * 100.0, mine.size, 1e-9);
	// as thick to look through at any size
	EXPECT_NEAR(its.taken * its.thickness, mine.taken * mine.thickness, 1e-9);
	EXPECT_EQ(its.drift, (Vector3d{6.0, 0.0, 0.0}));
}

TEST(Heavens, SillyKeysStayNumbers)
{
	for (double silly : {std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity(), -1e30, 0.0, 1e30})
	{
		std::vector<HeavenPart> parts;
		for (auto kind : world::HeavenKinds)
		{
			auto part = Part(kind, static_cast<int>(parts.size()) + 1);
			part.parent = 1;
			part.values.fill({silly, silly, silly});
			if (std::isfinite(silly))
				part.values[0].x = static_cast<double>(parts.size() % 4);
			part.values[world::atmosphere_key::Physical].x = 1.0;
			parts.push_back(part);
		}
		auto heavens = Made(parts, 10.0);
		for (const auto& position : {Vector3d{}, Vector3d{0.0, 0.0, 5000.0}, Vector3d{1e6, 1e6, -1e6}})
			EXPECT_TRUE(std::isfinite(world::AirDensityAt(heavens, position, 2.0))) << silly;
		for (const auto& star : heavens.stars)
			EXPECT_TRUE(std::isfinite(math::Length(star.direction))) << silly;
	}
}

TEST(Heavens, HammerHasTheSameKeys)
{
	auto fgd = Fgd();
	ASSERT_FALSE(fgd.empty());
	for (auto kind : world::HeavenKinds)
	{
		std::string name(world::ClassOf(kind));
		auto start = fgd.find("= " + name + " :");
		ASSERT_NE(start, std::string::npos) << name;
		auto end = fgd.find("@PointClass", start);
		auto text = fgd.substr(start, end == std::string::npos ? end : end - start);
		for (const auto& key : world::KeysOf(kind))
		{
			std::smatch match;
			if (key.type == world::HeavenKeyType::Text)
			{
				EXPECT_NE(text.find("\t" + std::string(key.name) + "(string) : \""), std::string::npos) << name << " " << key.name;
				continue;
			}
			std::regex line("\t" + std::string(key.name) + "\\((\\w+)\\) : \"[^\"]+\" : \"?([^\"\\s=][^\"=\r\n]*)\"?");
			ASSERT_TRUE(std::regex_search(text, match, line)) << name << " " << key.name;
			auto numbers = world::NumbersIn(match[2].str());
			bool three = key.type == world::HeavenKeyType::Color || key.type == world::HeavenKeyType::Vector;
			ASSERT_EQ(numbers.size(), three ? 3u : 1u) << name << " " << key.name << " " << match[2];
			numbers.resize(3);
			EXPECT_EQ((Vector3d{numbers[0], numbers[1], numbers[2]}), key.usual) << name << " " << key.name;
			EXPECT_EQ(match[1] == "color255", key.type == world::HeavenKeyType::Color) << key.name;
		}
	}
}

TEST(Heavens, MotionComesFromPlaces)
{
	constexpr double Tick = 1.0 / 66.0;
	auto place = [](double yaw, const Vector3d& origin) { return math::AngleMatrix({0.0f, static_cast<float>(yaw), 0.0f}, origin); };
	auto motion = air::MotionBetween(place(10.0, {1e6, 0.0, 0.0}), place(11.0, {1e6 + 5.0, 0.0, -1.0}), Tick);
	ExpectSame(motion.velocity, {330.0, 0.0, -66.0}, 1e-6);
	ExpectSame(motion.spin, {0.0, 0.0, math::DegToRad(66.0)}, 1e-5);
	auto still = air::MotionBetween(place(10.0, {}), place(10.0, {}), Tick);
	EXPECT_EQ(still.velocity, Vector3d{});
	EXPECT_NEAR(math::Length(still.spin), 0.0, 1e-9);
	EXPECT_EQ(air::MotionBetween(place(0.0, {}), place(90.0, {1.0, 0.0, 0.0}), 0.0).velocity, Vector3d{});
	// put somewhere else for one frame
	auto jump = air::MotionBetween(place(0.0, {}), place(90.0, {30000.0, 0.0, 0.0}), Tick);
	EXPECT_EQ(air::Slower(jump, still).velocity, Vector3d{});
	ExpectSame(air::Slower(jump, motion).spin, motion.spin);
}
