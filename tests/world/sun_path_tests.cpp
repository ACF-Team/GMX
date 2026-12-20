#include "gmx/world/sun_path.h"

#include <gtest/gtest.h>

#include <cmath>
#include <numbers>

using namespace gmx;

namespace
{
	constexpr double Degrees = std::numbers::pi / 180.0;

	/// Noon's sun 50 degrees up in the south (-y)
	math::Vector3d SouthNoon()
	{
		return {0.0, -std::cos(50.0 * Degrees), std::sin(50.0 * Degrees)};
	}

	void ExpectNear(const math::Vector3d& a, const math::Vector3d& b)
	{
		EXPECT_NEAR(a.x, b.x, 1e-9);
		EXPECT_NEAR(a.y, b.y, 1e-9);
		EXPECT_NEAR(a.z, b.z, 1e-9);
	}
}

TEST(SunPath, NoonIsTheMapsSun)
{
	ExpectNear(world::DayCycleSun(SouthNoon(), 12.0), SouthNoon());
}

TEST(SunPath, RisesInTheEastSetsInTheWest)
{
	ExpectNear(world::DayCycleSun(SouthNoon(), 6.0), {1.0, 0.0, 0.0});
	ExpectNear(world::DayCycleSun(SouthNoon(), 18.0), {-1.0, 0.0, 0.0});
}

TEST(SunPath, MidnightIsUnderTheHorizon)
{
	auto noon = SouthNoon();
	ExpectNear(world::DayCycleSun(noon, 0.0), -noon);
	ExpectNear(world::DayCycleSun(noon, 24.0), -noon);
}

TEST(SunPath, MorningAndAfternoonMirror)
{
	for (double hours = 1.0; hours < 6.0; hours += 1.0)
	{
		auto morning = world::DayCycleSun(SouthNoon(), 12.0 - hours);
		auto afternoon = world::DayCycleSun(SouthNoon(), 12.0 + hours);
		EXPECT_NEAR(morning.z, afternoon.z, 1e-9);
		EXPECT_NEAR(morning.x, -afternoon.x, 1e-9);
		EXPECT_NEAR(morning.y, afternoon.y, 1e-9);
		EXPECT_NEAR(math::Length(morning), 1.0, 1e-9);
		EXPECT_GT(morning.z, 0.0);
	}
}

TEST(SunPath, AnyNoonAzimuth)
{
	for (double azimuth = 0.0; azimuth < 360.0; azimuth += 45.0)
	{
		double a = azimuth * Degrees, e = 35.0 * Degrees;
		math::Vector3d noon{std::cos(e) * std::cos(a), std::cos(e) * std::sin(a), std::sin(e)};
		ExpectNear(world::DayCycleSun(noon, 12.0), noon);
		// on the horizon at 6 and 18, square to noon's way
		auto six = world::DayCycleSun(noon, 6.0);
		EXPECT_NEAR(six.z, 0.0, 1e-9);
		EXPECT_NEAR(six.x * noon.x + six.y * noon.y, 0.0, 1e-9);
		EXPECT_NEAR(math::Length(six), 1.0, 1e-9);
	}
}

TEST(SunPath, OverheadNoon)
{
	auto six = world::DayCycleSun({0.0, 0.0, 1.0}, 6.0);
	EXPECT_NEAR(six.z, 0.0, 1e-9);
	EXPECT_NEAR(math::Length(six), 1.0, 1e-9);
}
