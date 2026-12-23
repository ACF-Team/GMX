#include "gmx/world/air_light.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <numbers>

using namespace gmx;
using math::Vector3d;

namespace
{
	double SineOf(double degrees) { return std::sin(degrees * std::numbers::pi / 180.0); }
	double Sum(const Vector3d& v) { return v.x + v.y + v.z; }

	const world::AirLight& Earth()
	{
		static const world::AirLight light(world::EarthAtmosphere(1.0));
		return light;
	}
}

TEST(AirLight, StraightDownIsWhatTheAirLeaves)
{
	// the gas over sea level is as deep as its scale height at that density, 8.4 km or so
	const auto through = Earth().Through(0.0, 1.0);
	const Vector3d gas{7.172e-6, 14.345e-6, 32.66e-6};
	for (std::size_t i = 0; i < 3; ++i)
	{
		const double least = gas[i] * 8000.0 + 8.4e-6 * 1200.0, most = least + gas[i] * 900.0 + 0.045;
		EXPECT_LT(through[i], std::exp(-least)) << i;
		EXPECT_GT(through[i], std::exp(-most)) << i;
	}
}

TEST(AirLight, LowSunIsRed)
{
	const auto high = Earth().Through(0.0, SineOf(60.0)), low = Earth().Through(0.0, SineOf(1.0));
	EXPECT_GT(high.z / high.x, 0.7);
	EXPECT_LT(low.z / low.x, 0.01);
	EXPECT_LT(Sum(low), Sum(high) * 0.2);
}

TEST(AirLight, SunSetsBehindTheHorizon)
{
	EXPECT_EQ(Sum(Earth().Through(0.0, SineOf(-1.0))), 0.0);
	// from high up it's still there
	EXPECT_GT(Sum(Earth().Through(21000.0, SineOf(-1.0))), 0.0);
	EXPECT_EQ(Sum(Earth().Through(21000.0, SineOf(-6.0))), 0.0);
	// nothing's in its way out of the air
	EXPECT_EQ(Earth().Through(200000.0, 0.0), (Vector3d{1.0, 1.0, 1.0}));
	EXPECT_EQ(Sum(Earth().Through(200000.0, -1.0)), 0.0);
}

TEST(AirLight, SkyIsBlueAndDimmerThanTheSun)
{
	const auto sky = Earth().Sky(0.0, SineOf(50.0)), sun = Earth().Through(0.0, SineOf(50.0));
	EXPECT_GT(sky.z, sky.y);
	EXPECT_GT(sky.y, sky.x);
	const double share = Sum(sky) / (Sum(sun) * SineOf(50.0));
	EXPECT_GT(share, 0.08);
	EXPECT_LT(share, 0.35);
	// no more comes down than comes in
	for (std::size_t i = 0; i < 3; ++i)
		EXPECT_LT(sky[i] + sun[i] * SineOf(50.0), SineOf(50.0));
}

TEST(AirLight, DuskFallsSmoothly)
{
	double last = std::log(Sum(Earth().Sky(0.0, SineOf(5.0)))), lastStep = 0.0;
	for (double degrees = 4.9; degrees > -11.0; degrees -= 0.1)
	{
		const double now = std::log(Sum(Earth().Sky(0.0, SineOf(degrees)))), step = now - last;
		EXPECT_LT(step, 0.0) << degrees;
		if (lastStep != 0.0)
			EXPECT_NEAR(step, lastStep, 0.05) << degrees;
		last = now;
		lastStep = step;
	}
}

TEST(AirLight, ClimbingChangesLittleAtATime)
{
	for (double degrees : {50.0, 5.0, -3.0})
	{
		double last = Sum(Earth().Sky(0.0, SineOf(degrees)));
		const double most = last;
		for (double height = 100.0; height < 110000.0; height += 100.0)
		{
			const double now = Sum(Earth().Sky(height, SineOf(degrees)));
			EXPECT_NEAR(now, last, most * 0.03) << degrees << " degrees, " << height << " m";
			last = now;
		}
		EXPECT_EQ(last, 0.0);
	}
}

TEST(AirLight, VersionGoesByTheAirAlone)
{
	auto air = world::EarthAtmosphere(1.0);
	const auto version = world::AirLight::VersionOf(air);
	air.place.SetOrigin({1000.0, 2.0, 3.0});
	air.velocity = {5.0, 0.0, 0.0};
	air.id = 7;
	EXPECT_EQ(world::AirLight::VersionOf(air), version);
	air.makeup.haze *= 1.01;
	EXPECT_NE(world::AirLight::VersionOf(air), version);
}

TEST(AirLight, SameForAnyScale)
{
	const world::AirLight units(world::EarthAtmosphere(52.4934));
	const auto a = units.Sky(1000.0 * 52.4934, SineOf(20.0)), b = Earth().Sky(1000.0, SineOf(20.0));
	for (std::size_t i = 0; i < 3; ++i)
		EXPECT_NEAR(a[i] / b[i], 1.0, 1e-9);
}
