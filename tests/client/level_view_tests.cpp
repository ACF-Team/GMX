#include "gmx/client/level_renderer.h"
#include "gmx/client/level_view.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>

// Linked with gmx_draw alone: nothing of the game's is there for it

using namespace gmx;
using namespace gmx::client;
using math::Vector3d;

namespace
{
	struct Clip
	{
		double x, y, z, w;
	};

	Clip Project(const LevelSpace& space, const Vector3d& point)
	{
		const auto p = point - space.frame;
		const double in[4] = {p.x, p.y, p.z, 1.0};
		double view[4]{}, out[4]{};
		for (std::size_t r = 0; r < 4; ++r)
			for (std::size_t c = 0; c < 4; ++c)
				view[r] += space.view[r * 4 + c] * in[c];
		for (std::size_t r = 0; r < 4; ++r)
			for (std::size_t c = 0; c < 4; ++c)
				out[r] += space.projection[r * 4 + c] * view[c];
		return {out[0] / out[3], out[1] / out[3], out[2] / out[3], out[3]};
	}

	bool Inside(const LevelSpace& space, const Vector3d& point)
	{
		return std::ranges::all_of(space.frustum, [&](const auto& plane) { return math::Dot(Vector3d(plane.normal), point - space.frame) >= plane.distance; });
	}

	class EmptyHost final : public DrawHost
	{
	public:
		std::shared_ptr<const level::Level> Level() override { return nullptr; }
		void* Materials() override { return nullptr; }
		void* HardwareConfig() override { return nullptr; }
		IGmxShaderApi* ShaderApi() override { return nullptr; }
		std::optional<std::vector<std::uint8_t>> ReadFile(const std::string&) override { return std::nullopt; }
	};
}

TEST(LevelView, SeesAlongItsAngles)
{
	LevelCamera camera;
	camera.eye = {2251600.0, -3146628.0, 6356.0};
	camera.angles = {0.0, 90.0, 0.0};
	camera.aspect = 16.0 / 9.0;
	auto space = SpaceOf(camera);
	auto ahead = Project(space, camera.eye + Vector3d{0.0, 1000.0, 0.0});
	EXPECT_NEAR(ahead.x, 0.0, 1e-6);
	EXPECT_NEAR(ahead.y, 0.0, 1e-6);
	EXPECT_NEAR(ahead.w, 1000.0, 1e-6);
	// 90 degrees across: as far to the right as ahead is the edge
	EXPECT_NEAR(Project(space, camera.eye + Vector3d{1000.0, 1000.0, 0.0}).x, 1.0, 1e-6);
	EXPECT_NEAR(Project(space, camera.eye + Vector3d{0.0, 1000.0, 1000.0 * 9.0 / 16.0}).y, 1.0, 1e-6);
	// pitch goes down
	camera.angles[0] = 45.0;
	EXPECT_NEAR(Project(SpaceOf(camera), camera.eye + Vector3d{0.0, 1000.0, -1000.0}).y, 0.0, 1e-6);
}

TEST(LevelView, FrustumHoldsWhatProjectsIntoIt)
{
	LevelCamera camera;
	camera.eye = {-90000.0, 40000.0, 1200.0};
	camera.angles = {12.0, -130.0, 25.0};
	camera.aspect = 1.5;
	for (double halfHeight : {0.0, 700.0})
	{
		camera.halfHeight = halfHeight;
		auto space = SpaceOf(camera);
		int inside = 0;
		for (int i = 0; i < 4000; ++i)
		{
			auto at = [&](int k) { return std::fmod(i * (0.754877666 + 0.1 * k) + 0.31 * k, 1.0) * 6000.0 - 3000.0; };
			auto point = camera.eye + Vector3d{at(0), at(1), at(2)};
			auto clip = Project(space, point);
			double edge = std::max({std::abs(clip.x), std::abs(clip.y), std::abs(clip.z * 2.0 - 1.0)});
			// on the edge either will do
			if (std::abs(edge - 1.0) < 1e-4)
				continue;
			bool seen = clip.w > 0.0 && edge < 1.0;
			EXPECT_EQ(Inside(space, point), seen) << i;
			inside += seen;
		}
		EXPECT_GT(inside, 50);
	}
}

TEST(LevelView, OrthographicKeepsSizesAndCutsAtItsEye)
{
	LevelCamera camera;
	camera.eye = {100.0, 200.0, 5000.0};
	camera.angles = {90.0, 0.0, 0.0};
	camera.halfHeight = 400.0;
	camera.aspect = 2.0;
	camera.zNear = 0.0;
	auto space = SpaceOf(camera);
	for (double down : {10.0, 4000.0})
	{
		EXPECT_NEAR(Project(space, camera.eye + Vector3d{400.0, 0.0, -down}).y, 1.0, 1e-9);
		EXPECT_NEAR(Project(space, camera.eye + Vector3d{0.0, -800.0, -down}).x, 1.0, 1e-9);
	}
	EXPECT_TRUE(Inside(space, camera.eye - Vector3d{0.0, 0.0, 1.0}));
	EXPECT_FALSE(Inside(space, camera.eye + Vector3d{0.0, 0.0, 1.0}));
}

TEST(LevelView, NeedsAMaterialSystem)
{
	EmptyHost host;
	EXPECT_FALSE(StartLevelViews(host));
}
