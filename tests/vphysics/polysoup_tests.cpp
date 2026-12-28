#include "gmx/vphysics/polysoup.h"

#include "gmx/vphysics/level_physics_sites.h"
#include "vphysics/game_vphysics.h"

#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <initializer_list>
#include <limits>
#include <random>

using namespace gmx::vphysics;

namespace
{
	using Triangle = std::array<Vector3f, 3>;

	/// Whether vphysics keeps a triangle handed to it straight, beside one it does
	bool Keeps(const Triangle& triangle)
	{
		auto* collision = PhysicsInterfaces().collision;
		auto size = [&](std::initializer_list<Triangle> triangles) {
			auto* soup = Virtual<void* (*)(void*)>(collision, *sites::PolysoupCreateSlot.Get())(collision);
			for (const auto& t : triangles)
				Virtual<void (*)(void*, void*, const Vector3f&, const Vector3f&, const Vector3f&, int)>(collision, *sites::PolysoupAddTriangleSlot.Get())(
					collision, soup, t[0], t[1], t[2], 0);
			auto* collide = Virtual<void* (*)(void*, void*, bool)>(collision, *sites::ConvertPolysoupToCollideSlot.Get())(collision, soup, false);
			Virtual<void (*)(void*, void*)>(collision, *sites::PolysoupDestroySlot.Get())(collision, soup);
			auto bytes = test::BytesOf(collide).size();
			test::DestroyCollide(collide);
			return bytes;
		};
		const Triangle big{Vector3f{0, 0, 0}, {0, 100, 0}, {100, 0, 0}};
		static const auto alone = size({big});
		return size({big, triangle}) > alone;
	}
}

TEST(Polysoup, LeavesOutWhatVphysicsDrops)
{
	if (!test::LoadGameVphysics())
		GTEST_SKIP() << "no vphysics.dll";
	std::mt19937 random(7);
	std::uniform_real_distribution<float> unit(-1.0f, 1.0f);
	int dropped = 0, kept = 0;
	for (int i = 0; i < 20000; ++i)
	{
		// its area on both sides of the smallest vphysics keeps, near its corner and far from it
		const float away = i % 4 == 0 ? 0.0f : i % 4 == 1 ? 100.0f : i % 4 == 2 ? 4000.0f : 60000.0f;
		const float side = std::exp(unit(random) * 5.0f);
		Vector3f a{unit(random) * away, unit(random) * away, unit(random) * away};
		Vector3f along{unit(random), unit(random), unit(random)}, across{unit(random), unit(random), unit(random)};
		const float height = 1.55e-3f / side * (1.0f + unit(random) * (i % 3 == 0 ? 1e-5f : 0.9f));
		const Vector3f normal{along.y * across.z - along.z * across.y, along.z * across.x - along.x * across.z, along.x * across.y - along.y * across.x};
		const float length = std::sqrt(normal.x * normal.x + normal.y * normal.y + normal.z * normal.z);
		if (length < 1e-3f)
			continue;
		Triangle triangle{a, {a.x + along.x * side, a.y + along.y * side, a.z + along.z * side},
			{a.x + across.x * height / length, a.y + across.y * height / length, a.z + across.z * height / length}};
		const bool keeps = Keeps(triangle);
		(keeps ? kept : dropped)++;
		ASSERT_EQ(HasNoArea(triangle[0], triangle[1], triangle[2]), !keeps) << "triangle " << i;
	}
	EXPECT_GT(dropped, 2000);
	EXPECT_GT(kept, 2000);
	const float nan = std::numeric_limits<float>::quiet_NaN();
	EXPECT_TRUE(HasNoArea({nan, 0, 0}, {0, 100, 0}, {100, 0, 0}));
	EXPECT_TRUE(HasNoArea({5, 5, 5}, {5, 5, 5}, {5, 5, 5}));
}

TEST(Polysoup, NothingWithoutTriangles)
{
	if (!test::LoadGameVphysics())
		GTEST_SKIP() << "no vphysics.dll";
	Polysoup soup(PhysicsInterfaces().collision);
	EXPECT_EQ(soup.Collide(), nullptr);
	soup.Add({1, 1, 1}, {1, 1, 1}, {2, 2, 2});
	EXPECT_EQ(soup.Triangles(), 0u);
	EXPECT_EQ(soup.Collide(), nullptr);
}
