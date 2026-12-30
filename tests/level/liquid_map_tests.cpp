#include "gmx/level/level.h"

#include <gtest/gtest.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

// The liquids of a map gmxbsp wrote, from GMX_LEVEL_TEST_MAP. Skipped without one that has rivers

namespace
{
	std::shared_ptr<gmx::level::Level> TestMap()
	{
		std::string path;
#ifdef _WIN32
		char* value = nullptr;
		std::size_t length = 0;
		if (_dupenv_s(&value, &length, "GMX_LEVEL_TEST_MAP") == 0 && value)
			path = value;
		std::free(value);
#else
		if (const char* value = std::getenv("GMX_LEVEL_TEST_MAP"))
			path = value;
#endif
		std::ifstream file(path, std::ios::binary);
		const std::vector<std::uint8_t> data((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
		gmxmap::Map map;
		std::string error;
		if (path.empty() || !gmxmap::HasDirectory(data.data(), data.size()) || !gmxmap::Load(data.data(), data.size(), map, &error))
			return nullptr;
		auto level = gmx::level::Level::Load("test", std::move(map));
		return level ? *level : nullptr;
	}
}

TEST(LevelLiquids, RunIntoEachOtherWithoutAStep)
{
	const auto level = TestMap();
	if (!level || level->rivers.Empty())
		GTEST_SKIP() << "GMX_LEVEL_TEST_MAP isn't a map with rivers";
	const auto at = [&](double x, double y, double z, gmx::liquid::Place& place) {
		if (!level->LiquidAt(x, y, z, place))
			return false;
		const auto ground = level->GroundHeightNear(x, y, place.surface);
		return !ground || *ground < place.surface - 1.0;
	};
	int joined = 0;
	double step = 0.0, change = 0.0;
	gmx::math::Vector3d worst, other;
	for (const auto& surface : level->rivers.All())
	{
		for (const auto& corner : surface->Made().corners)
		{
			if (corner.share < 0.999f)
				continue;
			++joined;
			const double x = surface->Corner()[0] + corner.x, y = surface->Corner()[1] + corner.y, z = surface->Corner()[2] + corner.z;
			for (int way = 0; way < 4; ++way)
			{
				const double dx = std::cos(way * 0.7853981634), dy = std::sin(way * 0.7853981634);
				gmx::liquid::Place before{};
				bool was = false;
				for (int i = -400; i <= 400; ++i)
				{
					gmx::liquid::Place place{};
					const double px = x + dx * i, py = y + dy * i;
					const bool is = at(px, py, z, place);
					if (is && was)
					{
						if (const double by = std::abs(place.surface - before.surface); by > step)
						{
							step = by;
							worst = {px, py, place.surface};
						}
						if (const double by = std::hypot(place.flow[0] - before.flow[0], place.flow[1] - before.flow[1]); by > change)
						{
							change = by;
							other = {px, py, place.surface};
						}
					}
					before = place;
					was = is;
				}
			}
		}
	}
	std::printf("%d corners run into another liquid. From one unit to the next the surface changes by %.3f at most, at %.0f %.0f %.0f, and the flow by %.2f, at %.0f %.0f %.0f\n", joined, step,
		worst.x, worst.y, worst.z, change, other.x, other.y, other.z);
	EXPECT_GT(joined, 0);
	EXPECT_LT(step, 0.5);
	EXPECT_LT(change, 4.0);
}
