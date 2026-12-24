#include "gmx/world/land_bend.h"

#include <gtest/gtest.h>

#include <numbers>

using gmx::math::Vector3d;
using gmx::world::LandBend;

namespace
{
	constexpr double Radius = 1000.0, Pi = std::numbers::pi;

	void ExpectNear(const Vector3d& a, const Vector3d& b, double by)
	{
		EXPECT_NEAR(a.x, b.x, by);
		EXPECT_NEAR(a.y, b.y, by);
		EXPECT_NEAR(a.z, b.z, by);
	}
}

TEST(LandBend, WholePlanetCloses)
{
	const LandBend bend{1.0, Radius, 500.0, {0.0, 0.0, 500.0}, 0.0};
	const Vector3d middle{0.0, 0.0, -Radius};
	// under the eye it stays, both edges are the far side, and the poles are points
	ExpectNear(bend.Of(Vector3d{0.0, 0.0, 0.0}), {0.0, 0.0, 0.0}, 1e-9);
	ExpectNear(bend.Of(Vector3d{Pi * Radius, 0.0, 0.0}), {0.0, 0.0, -2.0 * Radius}, 1e-9);
	ExpectNear(bend.Of(Vector3d{-Pi * Radius, 0.0, 0.0}), {0.0, 0.0, -2.0 * Radius}, 1e-9);
	ExpectNear(bend.Of(Vector3d{700.0, Pi * 0.5 * Radius, 0.0}), {0.0, Radius, -Radius}, 1e-9);
	for (double x = -3000.0; x <= 3000.0; x += 250.0)
	{
		for (double y = -1500.0; y <= 1500.0; y += 250.0)
			EXPECT_NEAR(gmx::math::Length(bend.Of(Vector3d{x, y, 20.0}) - middle), Radius + 20.0, 1e-9);
	}
}

TEST(LandBend, UnderTheEyeStaysAnywhere)
{
	const double north = 1.1;
	const LandBend bend{1.0, Radius, 300.0, {400.0, north * Radius, 300.0}, north};
	ExpectNear(bend.Of(Vector3d{400.0, north * Radius, 0.0}), {400.0, north * Radius, 0.0}, 1e-9);
	// what's next to it isn't bent, and flat is flat
	const Vector3d beside{420.0, north * Radius, 300.0}, far{900.0, 200.0, 0.0};
	EXPECT_EQ(bend.Of(beside), beside);
	EXPECT_EQ((LandBend{0.0, Radius, 300.0, bend.eye, north}.Of(far)), far);
}

TEST(LandBend, BoundsHoldWhatsInThem)
{
	for (double share : {0.3, 1.0})
	{
		const LandBend bend{share, Radius, 700.0, {-200.0, 500.0, 700.0}, 0.5};
		const gmx::partition::Bounds box{{-1500.0, -900.0, -10.0}, {600.0, 1100.0, 30.0}};
		const auto bent = bend.Of(box);
		for (double x = box.min.x; x <= box.max.x; x += 21.0)
		{
			for (double y = box.min.y; y <= box.max.y; y += 20.0)
				EXPECT_TRUE(gmx::partition::Contains(bent, bend.Of(Vector3d{x, y, 7.0})));
		}
	}
}
