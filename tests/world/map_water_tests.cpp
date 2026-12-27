#include "gmx/world/map_water.h"

#include <gtest/gtest.h>

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>

namespace world = gmx::world;
using gmx::math::Vector3d;

namespace
{
	/// Looking along +x from eye, as far to each side as up and down
	gmx::math::Frustum Looking(double tangent, const Vector3d& eye)
	{
		const world::ViewAxes axes{{1.0, 0.0, 0.0}, {0.0, -1.0, 0.0}, {0.0, 0.0, 1.0}, {}};
		gmx::math::Frustum frustum{};
		frustum[4].normal = {1.0f, 0.0f, 0.0f};
		frustum[5].normal = {-1.0f, 0.0f, 0.0f};
		return world::FrustumOf(frustum, axes, {-tangent, tangent, -tangent, tangent}, eye);
	}

	world::MapWater Pond(const Vector3d& min, const Vector3d& max)
	{
		world::MapWater water;
		water.pieces.push_back({{min, {max.x, min.y, min.z}, max, {min.x, max.y, min.z}}, 0.0, {}});
		return water;
	}

	bool Inside(const gmx::math::Frustum& frustum, const Vector3d& point)
	{
		for (int i = 0; i < 4; ++i)
		{
			if (gmx::math::Dot(Vector3d(frustum[i].normal), point) < frustum[i].distance - 0.01)
				return false;
		}
		return true;
	}

	TEST(MapWater, AxesAreTheFrustums)
	{
		auto axes = world::AxesOf(Looking(0.75, {}));
		ASSERT_TRUE(axes);
		EXPECT_NEAR(axes->forward.x, 1.0, 1e-6);
		EXPECT_NEAR(axes->right.y, -1.0, 1e-6);
		EXPECT_NEAR(axes->up.z, 1.0, 1e-6);
		EXPECT_NEAR(axes->whole.left, -0.75, 1e-6);
		EXPECT_NEAR(axes->whole.right, 0.75, 1e-6);
		EXPECT_NEAR(axes->whole.bottom, -0.75, 1e-6);
		EXPECT_NEAR(axes->whole.top, 0.75, 1e-6);
	}

	TEST(MapWater, KeepsAllTheWaterReflects)
	{
		const Vector3d eye{0.0, 0.0, 100.0};
		const Vector3d under{0.0, 0.0, -100.0};
		const auto water = Pond({500.0, 100.0, 0.0}, {800.0, 300.0, 0.0});
		const auto whole = Looking(1.0, under);
		auto axes = world::AxesOf(whole);
		ASSERT_TRUE(axes);
		auto part = world::ReflectionShown(water, *axes, eye, {});
		ASSERT_TRUE(part);
		const auto narrowed = world::FrustumOf(whole, *axes, *part, under);
		// on past the water, the way each of its points reflects
		for (double x = 500.0; x <= 800.0; x += 50.0)
		{
			for (double y = 100.0; y <= 300.0; y += 50.0)
			{
				const Vector3d on{x, y, 0.0};
				EXPECT_TRUE(Inside(narrowed, under + (on - under) * 5.0)) << x << " " << y;
			}
		}
		// what's to the other side of the view isn't in it
		EXPECT_FALSE(Inside(narrowed, under + Vector3d{1000.0, -500.0, 200.0}));
		EXPECT_LT((part->right - part->left) * (part->top - part->bottom), 1.0);
	}

	TEST(MapWater, RipplesReachFurther)
	{
		auto water = Pond({500.0, -10.0, 0.0}, {600.0, 10.0, 0.0});
		auto axes = world::AxesOf(Looking(1.0, {0.0, 0.0, -100.0}));
		ASSERT_TRUE(axes);
		auto still = world::ReflectionShown(water, *axes, {0.0, 0.0, 100.0}, {});
		water.pieces[0].ripple = 0.1;
		auto rippled = world::ReflectionShown(water, *axes, {0.0, 0.0, 100.0}, {});
		ASSERT_TRUE(still && rippled);
		EXPECT_NEAR(still->left - rippled->left, 0.2, 1e-9);
		EXPECT_NEAR(rippled->top - still->top, 0.2, 1e-9);
	}

	TEST(MapWater, WaterUnderTheEyeIsCutAtTheView)
	{
		auto axes = world::AxesOf(Looking(1.0, {0.0, 0.0, -10.0}));
		ASSERT_TRUE(axes);
		auto part = world::ReflectionShown(Pond({-5000.0, -5000.0, 0.0}, {5000.0, 5000.0, 0.0}), *axes, {0.0, 0.0, 10.0}, {});
		ASSERT_TRUE(part);
		EXPECT_NEAR(part->left, -1.0, 1e-6);
		EXPECT_NEAR(part->right, 1.0, 1e-6);
		EXPECT_NEAR(part->top, 1.0, 1e-6);
	}

	TEST(MapWater, WaterThatIsntSeenTakesNoPart)
	{
		auto axes = world::AxesOf(Looking(1.0, {0.0, 0.0, -100.0}));
		ASSERT_TRUE(axes);
		EXPECT_FALSE(world::ReflectionShown(Pond({-900.0, 0.0, 0.0}, {-500.0, 100.0, 0.0}), *axes, {0.0, 0.0, 100.0}, {}));
		auto water = Pond({500.0, 0.0, 0.0}, {900.0, 100.0, 0.0});
		water.pieces[0].clusters = {3, 9};
		EXPECT_FALSE(world::ReflectionShown(water, *axes, {0.0, 0.0, 100.0}, {0b00000001, 0b00000001}));
		EXPECT_TRUE(world::ReflectionShown(water, *axes, {0.0, 0.0, 100.0}, {0b00000001, 0b00000010}));
	}

	TEST(MapWater, ReadsTheVisibilityRows)
	{
		world::MapWater water;
		water.clusters = 24;
		water.leafClusters = {-1, 1};
		// counts and offsets of 24 clusters, then cluster 1's row: a zero run of 2 and a byte
		water.vis.resize(4 + 24 * 8);
		const std::uint32_t row = static_cast<std::uint32_t>(water.vis.size());
		std::memcpy(water.vis.data() + 4 + 8, &row, 4);
		water.vis.insert(water.vis.end(), {0, 2, 0x80});
		EXPECT_EQ(water.SeenFrom(1), (std::vector<std::uint8_t>{0, 0, 0x80}));
		EXPECT_TRUE(water.SeenFrom(0).empty());
		EXPECT_TRUE(water.SeenFrom(7).empty());
	}

	// GMX_MAPS_DIR: a maps folder with gm_construct in it. Its materials aren't read, so any with water in the name count
	TEST(MapWater, ReadsAMap)
	{
		std::string folder;
#ifdef _WIN32
		char* value = nullptr;
		std::size_t length = 0;
		if (_dupenv_s(&value, &length, "GMX_MAPS_DIR") == 0 && value)
			folder = value;
		std::free(value);
#else
		if (const char* value = std::getenv("GMX_MAPS_DIR"))
			folder = value;
#endif
		std::ifstream map(folder + "/gm_construct.bsp", std::ios::binary);
		if (folder.empty() || !map)
			GTEST_SKIP() << "GMX_MAPS_DIR isn't set to a folder with gm_construct";
		auto water = world::ReadMapWater({
			[&](std::size_t offset, std::size_t size) -> std::optional<std::vector<std::uint8_t>> {
				std::vector<std::uint8_t> bytes(size);
				map.clear();
				map.seekg(static_cast<std::streamoff>(offset));
				if (!map.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(size)))
					return std::nullopt;
				return bytes;
			},
			[](const std::string& path) -> std::optional<world::Vmt> {
				world::Vmt vmt;
				if (path.find("water_13") != std::string::npos && path.find("beneath") == std::string::npos)
					vmt.parameters["$reflecttexture"] = "_rt_WaterReflection";
				return vmt;
			},
			[](const std::string&) { return std::nullopt; },
		});
		ASSERT_TRUE(water) << water.error();
		EXPECT_FALSE(water->moves);
		EXPECT_FALSE(water->pieces.empty());
		EXPECT_GT(water->clusters, 0);
		for (const auto& piece : water->pieces)
		{
			EXPECT_FALSE(piece.clusters.empty());
			EXPECT_DOUBLE_EQ(piece.ripple, 1.0);
			for (const auto& point : piece.points)
				EXPECT_NEAR(point.z, -160.0, 0.01);
		}
	}
}
