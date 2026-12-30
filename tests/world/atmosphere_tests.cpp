#include "gmx/world/atmosphere.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <numbers>

using namespace gmx;
using math::Vector3d;
using world::AirShape;

namespace
{
	constexpr double Metre = 1.0 / 0.01905;
	constexpr double Kilometre = 1000.0 * Metre;
	constexpr double NaN = std::numeric_limits<double>::quiet_NaN();

	/// U.S. Standard Atmosphere, 1976: kilometres, geometric, and density over sea level's
	constexpr double Standard[][2] = {
		{0, 1.0},
		{2, 8.2168e-1},
		{4, 6.6885e-1},
		{6, 5.3887e-1},
		{8, 4.2921e-1},
		{10, 3.3756e-1},
		{12, 2.5464e-1},
		{14, 1.8600e-1},
		{16, 1.3589e-1},
		{18, 9.9302e-2},
		{20, 7.2578e-2},
		{24, 3.8316e-2},
		{26, 2.7964e-2},
		{30, 1.5028e-2},
		{36, 5.9245e-3},
		{40, 3.2615e-3},
		{46, 1.3992e-3},
		{50, 8.3819e-4},
		{56, 4.1175e-4},
		{60, 2.5276e-4},
		{66, 1.1668e-4},
		{70, 6.7601e-5},
		{76, 2.8001e-5},
		{80, 1.5063e-5},
		{84, 7.9106e-6},
		{86, 5.6777e-6},
		{90, 2.8082e-6},
	};

	world::Atmosphere Physical(world::Atmosphere air)
	{
		air.physical = true;
		return air;
	}

	world::Atmosphere Plain(AirShape shape, double top)
	{
		world::Atmosphere air;
		air.shape = shape;
		air.top = top;
		air.falloff = top * 0.0793;
		air.physical = true;
		return air;
	}

	math::Matrix3x4d Turned(double degrees, const Vector3d& origin)
	{
		// around y: up leans toward x
		double a = degrees * std::numbers::pi / 180.0;
		math::Matrix3x4d place;
		place.SetColumn(0, {std::cos(a), 0.0, -std::sin(a)});
		place.SetColumn(1, {0.0, 1.0, 0.0});
		place.SetColumn(2, {std::sin(a), 0.0, std::cos(a)});
		place.SetOrigin(origin);
		return place;
	}

	/// The biggest change from one step to the next, of what At gives and of its slope
	template <class Fn>
	std::pair<double, double> Jumps(double from, double to, double step, Fn&& at)
	{
		double value = 0.0, slope = 0.0;
		double before = at(from), now = at(from + step);
		for (double x = from + 2.0 * step; x <= to; x += step)
		{
			double next = at(x);
			value = std::max(value, std::abs(next - now));
			slope = std::max(slope, std::abs((next - now) - (now - before)));
			before = now;
			now = next;
		}
		return {value, slope};
	}
}

TEST(Atmosphere, EarthIsTheStandardAtmosphere)
{
	auto earth = world::EarthAtmosphere(Metre);
	double worst = 0.0, at = 0.0;
	for (const auto& [kilometres, share] : Standard)
	{
		double off = std::abs(world::AirShareAt(earth, kilometres * Kilometre) / share - 1.0);
		if (off > worst)
			worst = off, at = kilometres;
	}
	RecordProperty("worst", std::to_string(worst));
	EXPECT_LT(worst, 0.07) << "at " << at << " km";
	for (double kilometres : {0.0, 12.0, 50.0, 85.0})
	{
		auto row = std::ranges::find_if(earth.layers, [&](const auto& layer) { return std::abs(layer.low - kilometres * Kilometre) < 1.0; });
		ASSERT_NE(row, earth.layers.end());
		EXPECT_NEAR(world::AirShareAt(earth, kilometres * Kilometre) / *row->share, 1.0, 1e-9);
	}
	EXPECT_EQ(world::AirShareAt(earth, 100.0 * Kilometre), 0.0);
	EXPECT_EQ(world::AirShareAt(earth, 120.0 * Kilometre), 0.0);
}

TEST(Atmosphere, WithoutLayersIsEarthsPlainCurve)
{
	auto air = world::EarthAtmosphere(Metre);
	air.layers.clear();
	EXPECT_NEAR(world::AirShareAt(air, 5.5 * Kilometre), 0.5, 0.001);
	EXPECT_NEAR(world::AirShareAt(air, 11.0 * Kilometre), 0.25, 0.001);
}

TEST(Atmosphere, NothingJumpsOnTheWayUp)
{
	auto earth = world::EarthAtmosphere(Metre);
	auto extras = earth;
	extras.layers[1].added = 0.3;
	extras.layers[2].added = 0.0001;
	auto plain = earth;
	plain.layers.clear();
	auto loose = earth;
	for (auto& layer : loose.layers)
		layer.falloff.reset();
	for (const auto& air : {earth, extras, plain, loose})
	{
		// in the logarithm: steep nowhere but where the air ends
		auto [value, slope] = Jumps(0.0, 94000.0, 1.0, [&](double metres) { return std::log(world::AirShareAt(air, metres * Metre)); });
		EXPECT_LT(value, 0.003);
		EXPECT_LT(slope, 2e-5);
		// a metre is at most a ten thousandth of the air
		std::tie(value, slope) = Jumps(0.0, 120000.0, 1.0, [&](double metres) { return world::AirShareAt(air, metres * Metre); });
		EXPECT_LT(value, 2e-4);
		EXPECT_LT(slope, 1e-7);
	}
	for (const auto& layer : earth.layers)
	{
		auto [value, slope] = Jumps(1.0, 120000.0, 1.0, [&](double metres) { return world::LayerPartAt(layer, metres * Metre); });
		EXPECT_LT(value, 4e-4);
		EXPECT_LT(slope, 1e-6);
	}
}

TEST(Atmosphere, LayersAreWholeInTheirMiddle)
{
	auto earth = world::EarthAtmosphere(Metre);
	EXPECT_EQ(world::LayerPartAt(earth.layers[0], 0.0), 1.0);
	EXPECT_EQ(world::LayerPartAt(earth.layers[0], 9.9 * Kilometre), 1.0);
	EXPECT_NEAR(world::LayerPartAt(earth.layers[0], 12.0 * Kilometre), 0.5, 1e-9);
	EXPECT_NEAR(world::LayerPartAt(earth.layers[1], 12.0 * Kilometre), 0.5, 1e-9);
	EXPECT_EQ(world::LayerPartAt(earth.layers[1], 30.0 * Kilometre), 1.0);
	EXPECT_EQ(world::LayerPartAt(earth.layers[1], 1.0 * Kilometre), 0.0);
	EXPECT_EQ(world::LayerPartAt(earth.layers[1], 61.0 * Kilometre), 0.0);
}

TEST(Atmosphere, SidesFade)
{
	auto box = Plain(AirShape::Box, 1e6);
	box.extents = {4000.0, 2000.0, 3000.0};
	box.sideFade = 500.0;
	auto island = Plain(AirShape::Island, 1e6);
	island.extents = {4000.0, 0.0, 0.0};
	island.sideFade = 500.0;
	for (const auto& air : {box, island})
	{
		EXPECT_EQ(world::AirCoverAt(air, {0.0, 0.0, 0.0}), 1.0);
		EXPECT_EQ(world::AirShareAt(air, Vector3d{3499.0, 0.0, 0.0}), 1.0);
		EXPECT_NEAR(world::AirShareAt(air, Vector3d{-3750.0, 0.0, 0.0}), 0.5, 1e-9);
		EXPECT_EQ(world::AirShareAt(air, Vector3d{4000.0, 0.0, 0.0}), 0.0);
		auto [value, slope] = Jumps(-5000.0, 5000.0, 1.0, [&](double x) { return world::AirShareAt(air, Vector3d{x, 0.0, 10.0}); });
		EXPECT_LT(value, 0.004);
		EXPECT_LT(slope, 3e-5);
	}
	EXPECT_EQ(world::AirShareAt(box, Vector3d{0.0, 2000.0, 0.0}), 0.0);
	EXPECT_GT(world::AirShareAt(island, Vector3d{0.0, 3000.0, 0.0}), 0.99);
}

TEST(Atmosphere, PlanetsAirIsAllRound)
{
	auto planet = world::EarthAtmosphere(Metre);
	planet.shape = AirShape::Planet;
	planet.seaLevel = 6360.0 * Kilometre;
	planet.place = Turned(73.0, {3e7, -2e7, 1e6});
	auto middle = planet.place.Origin();
	for (const auto& way : {Vector3d{1.0, 0.0, 0.0}, Vector3d{0.0, -1.0, 0.0}, math::Normalized(Vector3d{1.0, 2.0, -3.0})})
	{
		EXPECT_NEAR(world::HeightIn(planet, middle + way * (planet.seaLevel + 5.0 * Kilometre)), 5.0 * Kilometre, 1e-5);
		EXPECT_NEAR(world::AirShareAt(planet, middle + way * (planet.seaLevel + 12.0 * Kilometre)), 2.5464e-1, 1e-6);
		EXPECT_EQ(world::AirShareAt(planet, middle + way * (planet.seaLevel + 100.0 * Kilometre)), 0.0);
	}
	EXPECT_EQ(world::AirShareAt(planet, middle), 1.0);
}

TEST(Atmosphere, GoesByWhereItIsNow)
{
	auto air = Plain(AirShape::Box, 10000.0);
	air.extents = {20000.0, 20000.0, 20000.0};
	air.sideFade = 100.0;
	air.seaLevel = 50.0;
	double share = world::AirShareAt(air, Vector3d{300.0, -20.0, 850.0});
	EXPECT_NEAR(share, world::AirShareAt(air, 800.0), 1e-12);
	for (double far : {0.0, 1e6, -3e7})
	{
		Vector3d origin{far, 2.0 * far, -far};
		air.place = Turned(30.0, origin);
		auto position = origin + air.place.Column(0) * 300.0 - air.place.Column(1) * 20.0 + air.place.Column(2) * 850.0;
		EXPECT_NEAR(world::HeightIn(air, position), 800.0, 1e-7);
		EXPECT_NEAR(world::AirShareAt(air, position), share, 1e-9);
	}
}

TEST(Atmosphere, OnlyPhysicalAirSlowsThingsDown)
{
	world::Heavens heavens;
	EXPECT_EQ(world::AirDensityAt(heavens, {1.0, 2.0, 3.0}, 1.7), 1.7);
	heavens.atmospheres = {world::EarthAtmosphere(Metre)};
	EXPECT_EQ(world::AirDensityAt(heavens, {}, 1.7), 1.7);
	heavens.outside = 0.0;
	EXPECT_EQ(world::AirDensityAt(heavens, {}, 2.0), 0.0);
	heavens.atmospheres[0].physical = true;
	EXPECT_NEAR(world::AirDensityAt(heavens, {}, 2.0), 2.0, 1e-12);
	EXPECT_NEAR(world::AirDensityAt(heavens, {}, 1.0), 1.0, 1e-12);
	EXPECT_EQ(world::AirDensityAt(heavens, {}, 0.0), 0.0);
	EXPECT_NEAR(world::AirDensityAt(heavens, {0.0, 0.0, 12.0 * Kilometre}, 2.0), 2.0 * 2.5464e-1, 1e-6);
	EXPECT_EQ(world::AirDensityAt(heavens, {0.0, 0.0, 100.0 * Kilometre}, 2.0), 0.0);
}

TEST(Atmosphere, OutsideAirComesBackAtTheEdge)
{
	world::Heavens heavens;
	auto air = Plain(AirShape::Island, 1e7);
	air.extents = {4000.0, 0.0, 0.0};
	air.sideFade = 1000.0;
	air.density = 0.5;
	heavens.atmospheres = {air};
	EXPECT_NEAR(world::AirDensityAt(heavens, {}, 2.0), 0.5, 1e-9);
	EXPECT_EQ(world::AirDensityAt(heavens, {4000.0, 0.0, 0.0}, 2.0), 2.0);
	auto [value, slope] = Jumps(0.0, 6000.0, 1.0, [&](double x) { return world::AirDensityAt(heavens, {x, 0.0, 0.0}, 2.0); });
	EXPECT_LT(value, 0.003);
	EXPECT_LT(slope, 1.5e-5);
}

TEST(Atmosphere, TheThickestCountsAndItsAirMoves)
{
	world::Heavens heavens;
	auto thin = Plain(AirShape::Flat, 1e6);
	thin.density = 1.0;
	thin.velocity = {10.0, 0.0, 0.0};
	auto thick = Plain(AirShape::Island, 1e6);
	thick.extents = {1000.0, 0.0, 0.0};
	thick.sideFade = 100.0;
	thick.density = 3.0;
	thick.place.SetOrigin({5000.0, 0.0, 0.0});
	thick.velocity = {0.0, 7.0, 0.0};
	thick.spin = {0.0, 0.0, 2.0};
	heavens.atmospheres = {thin, thick};
	EXPECT_NEAR(world::AirDensityAt(heavens, {5000.0, 0.0, 0.0}, 2.0), 3.0, 1e-9);
	EXPECT_NEAR(world::AirDensityAt(heavens, {0.0, 0.0, 0.0}, 2.0), 1.0, 1e-9);
	EXPECT_EQ(world::AirVelocityAt(heavens, {0.0, 0.0, 0.0}), (Vector3d{10.0, 0.0, 0.0}));
	// 100 out along x, turning about z: 200 more along y
	EXPECT_EQ(world::AirVelocityAt(heavens, {5100.0, 0.0, 0.0}), (Vector3d{0.0, 207.0, 0.0}));
	EXPECT_EQ(world::AirVelocityAt(heavens, {0.0, 0.0, 2e6}), (Vector3d{}));
}

TEST(Atmosphere, SillyInputIsNoAir)
{
	auto finite = [](const world::Atmosphere& air) {
		world::Heavens heavens;
		heavens.atmospheres = {Physical(air)};
		for (double x : {-1e9, -100.0, 0.0, 1.0, 5e4, 5e6, 1e12, NaN, std::numeric_limits<double>::infinity()})
		{
			for (const auto& position : {Vector3d{x, 0.0, 0.0}, Vector3d{0.0, 0.0, x}, Vector3d{x, x, x}})
			{
				double share = world::AirShareAt(air, position);
				double density = world::AirDensityAt(heavens, position, 2.0);
				if (!(std::isfinite(share) && share >= 0.0 && std::isfinite(density) && density >= 0.0))
					return false;
				auto velocity = world::AirVelocityAt(heavens, position);
				if (std::isfinite(x) && !std::isfinite(math::Length(velocity)))
					return false;
			}
		}
		return true;
	};
	EXPECT_TRUE(finite({}));
	auto earth = world::EarthAtmosphere(Metre);
	for (auto shape : {AirShape::Flat, AirShape::Box, AirShape::Island, AirShape::Planet})
	{
		auto air = earth;
		air.shape = shape;
		EXPECT_TRUE(finite(air));
		for (auto field : {&world::Atmosphere::top, &world::Atmosphere::falloff, &world::Atmosphere::density, &world::Atmosphere::seaLevel,
				 &world::Atmosphere::sideFade})
		{
			for (double silly : {0.0, -5.0, NaN, std::numeric_limits<double>::infinity()})
			{
				auto changed = air;
				changed.extents = {1000.0, 0.0, -50.0};
				changed.*field = silly;
				changed.layers.clear();
				if (field != &world::Atmosphere::density || silly >= 0.0 || std::isnan(silly))
					EXPECT_TRUE(finite(changed)) << static_cast<int>(shape) << " " << silly;
				changed.layers = earth.layers;
				EXPECT_TRUE(finite(changed)) << static_cast<int>(shape) << " " << silly;
			}
		}
	}
	// overlapping, upside down, at one height, without size, NaN
	auto air = earth;
	std::swap(air.layers[1].low, air.layers[1].high);
	air.layers.push_back(air.layers[1]);
	air.layers.push_back({.low = 5.0 * Kilometre, .high = 5.0 * Kilometre, .blend = 10.0, .share = 0.0, .added = 1.0});
	air.layers.push_back({.low = -5.0 * Kilometre, .high = 70.0 * Kilometre, .blend = NaN, .share = 7.0});
	air.layers.push_back({.low = NaN, .high = NaN, .blend = NaN, .share = NaN, .falloff = NaN, .added = NaN});
	air.layers.push_back({.low = 20.0 * Kilometre, .high = 10.0 * Kilometre, .share = -1.0, .falloff = -1.0});
	EXPECT_TRUE(finite(air));
	// upside down is the same layer
	auto turned = earth;
	std::swap(turned.layers[1].low, turned.layers[1].high);
	EXPECT_EQ(world::AirShareAt(turned, 30.0 * Kilometre), world::AirShareAt(earth, 30.0 * Kilometre));
}

TEST(Atmosphere, CurveNeverPassesItsLayers)
{
	world::Atmosphere air;
	air.top = 1000.0;
	air.falloff = 79.3;
	air.layers = {
		{.low = 100.0, .high = 200.0, .share = 0.2, .falloff = 1.0},
		{.low = 200.0, .high = 300.0, .share = 0.9},
		{.low = 300.0, .high = 400.0, .share = 0.01, .falloff = 1e9},
	};
	for (double height = 0.0; height < 950.0; height += 0.5)
	{
		double share = world::AirShareAt(air, height);
		EXPECT_LE(share, 1.0 + 1e-12);
		if (height < 100.0)
			EXPECT_GE(share, 0.2 - 1e-12);
		else if (height < 200.0)
			EXPECT_TRUE(share >= 0.2 - 1e-12 && share <= 0.9 + 1e-12) << height;
		else if (height < 300.0)
			EXPECT_TRUE(share >= 0.01 - 1e-12 && share <= 0.9 + 1e-12) << height;
	}
}

TEST(Atmosphere, IsFastToAsk)
{
	world::Heavens heavens;
	heavens.atmospheres = {Physical(world::EarthAtmosphere(Metre))};
	constexpr int Count = 200000;
	double sum = 0.0;
	auto start = std::chrono::steady_clock::now();
	for (int i = 0; i < Count; ++i)
		sum += world::AirDensityAt(heavens, {static_cast<double>(i), 0.0, i * 20.0}, 2.0);
	auto each = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / Count;
	RecordProperty("nanoseconds", std::to_string(each));
	EXPECT_GT(sum, 0.0);
	EXPECT_LT(each, 5000.0);
}

TEST(Atmosphere, HowHighTheStarsAre)
{
	world::Heavens heavens;
	EXPECT_FALSE(world::StarHeightAt(heavens, {}));
	world::Star low, high;
	low.direction = math::Normalized(Vector3d{1.0, 0.0, -1.0});
	high.direction = math::Normalized(Vector3d{0.0, 2.0, 2.0});
	heavens.stars = {low, high};
	EXPECT_NEAR(*world::StarHeightAt(heavens, {5.0, 5.0, 5.0}), 45.0, 1e-9);
	// one that's somewhere is seen from there
	heavens.stars = {low};
	heavens.stars[0].position = Vector3d{0.0, 0.0, 1000.0};
	EXPECT_NEAR(*world::StarHeightAt(heavens, {1000.0, 0.0, 0.0}), 45.0, 1e-9);
	// day on one side of a planet is night on the other
	auto planet = world::EarthAtmosphere(Metre);
	planet.shape = AirShape::Planet;
	planet.seaLevel = 6360.0 * Kilometre;
	planet.place = Turned(73.0, {3e7, -2e7, 1e6});
	const auto middle = planet.place.Origin();
	const double ground = planet.seaLevel + 10.0 * Metre;
	heavens.atmospheres = {planet};
	heavens.stars[0].position.reset();
	heavens.stars[0].direction = {1.0, 0.0, 0.0};
	EXPECT_NEAR(*world::StarHeightAt(heavens, middle + Vector3d{ground, 0.0, 0.0}), 90.0, 1e-3);
	EXPECT_NEAR(*world::StarHeightAt(heavens, middle - Vector3d{ground, 0.0, 0.0}), -90.0, 1e-3);
	EXPECT_NEAR(*world::StarHeightAt(heavens, middle + Vector3d{0.0, ground, 0.0}), 0.0, 1e-6);
}
