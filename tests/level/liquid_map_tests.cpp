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

namespace
{
	using gmx::liquid::Place;

	struct Most
	{
		double by = 0.0;
		gmx::math::Vector3d at;

		void Take(double its, double x, double y, double z)
		{
			if (its > by)
				*this = {its, {x, y, z}};
		}
	};

	/// How much the surface and the flow change at once, near where liquids run into each other
	int Steps(const gmx::level::Level& level, Most& surface, Most& flow)
	{
		// wet there, for something at that height
		const auto wet = [&](double x, double y, double z, Place& place) {
			if (!level.LiquidAt(x, y, z, place))
				return false;
			const auto ground = level.GroundHeightNear(x, y, place.surface);
			return !ground || *ground < place.surface - 1.0;
		};
		const auto rise = [](const Place& a, const Place& b) { return std::abs(a.surface - b.surface); };
		const auto turn = [](const Place& a, const Place& b) { return std::hypot(a.flow[0] - b.flow[0], a.flow[1] - b.flow[1]); };
		int joined = 0;
		for (const auto& river : level.rivers.All())
		{
			for (const auto& corner : river->Made().corners)
			{
				if (corner.share < 0.999f)
					continue;
				++joined;
				const double x = river->Corner()[0] + corner.x, y = river->Corner()[1] + corner.y, z = river->Corner()[2] + corner.z;
				for (int way = 0; way < 4; ++way)
				{
					const double dx = std::cos(way * 0.7853981634), dy = std::sin(way * 0.7853981634);
					Place before{};
					bool was = false;
					for (int i = -400; i <= 400; ++i)
					{
						Place place{};
						const bool is = wet(x + dx * i, y + dy * i, was ? before.surface : z, place);
						// a slope gets less the closer the two are, a step doesn't
						for (const bool ofFlow : {false, true})
						{
							const auto& change = ofFlow ? +turn : +rise;
							Place a = before, b = place;
							double from = i - 1, to = i;
							bool both = is && was;
							for (int halves = 0; both && halves < 10 && change(a, b) > 0.1; ++halves)
							{
								Place middle{};
								const double t = (from + to) * 0.5;
								both = wet(x + dx * t, y + dy * t, a.surface, middle);
								if (change(a, middle) > change(middle, b))
									b = middle, to = t;
								else
									a = middle, from = t;
							}
							if (both)
								(ofFlow ? flow : surface).Take(change(a, b), x + dx * to, y + dy * to, b.surface);
						}
						before = place;
						was = is;
					}
				}
			}
		}
		return joined;
	}
}

TEST(LevelLiquids, RunIntoEachOtherWithoutAStep)
{
	const auto level = TestMap();
	if (!level || level->rivers.Empty())
		GTEST_SKIP() << "GMX_LEVEL_TEST_MAP isn't a map with rivers";
	std::vector<std::uint32_t> models;
	for (const auto& body : level->liquidBodies)
	{
		if (body.model && body.low > 0.0)
			models.push_back(body.model);
	}
	// as the map starts, all of them full, and each one half way down
	for (std::size_t standing = 0; standing < models.size() + 2; ++standing)
	{
		for (std::size_t m = 0; standing && m < models.size(); ++m)
		{
			double low = 0.0, high = 0.0;
			level->liquidMoves->RangeOf(models[m], low, high);
			level->liquidMoves->Set(models[m], m + 2 == standing ? low * -0.5 : 0.0, level->liquidMoves->FlowOf(models[m]));
		}
		Most surface, flow;
		const int joined = Steps(*level, surface, flow);
		std::printf("%zu: %d corners run into another liquid. The surface has a step of %.3f at most, at %.0f %.0f %.0f, and the flow one of %.2f, at %.0f %.0f %.0f\n", standing, joined, surface.by, surface.at.x,
			surface.at.y, surface.at.z, flow.by, flow.at.x, flow.at.y, flow.at.z);
		EXPECT_GT(joined, 0);
		EXPECT_LT(surface.by, 0.3);
		EXPECT_LT(flow.by, 4.0);
	}
}
