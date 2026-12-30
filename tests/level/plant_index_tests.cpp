#include "gmx/level/plant_index.h"

#include <gtest/gtest.h>

#include <cmath>
#include <cstdint>
#include <random>
#include <vector>

namespace
{
	using gmx::math::Vector3d;

	/// Squares of foliage from (-2, -2) to (1, 1) with these many plants each, one after another, some of them empty
	void AddPlants(gmx::level::Level& level, std::mt19937& random, const std::vector<std::uint32_t>& counts)
	{
		level.foliageModels = {{0, gmxmap::InstanceSolid}, {1, 0}, {2, gmxmap::InstanceSolid}};
		std::size_t next = 0;
		for (int y = -2; y < 2; ++y)
		{
			for (int x = -2; x < 2; ++x)
			{
				const auto count = counts[next++ % counts.size()];
				if (count == 0)
					continue;
				level.foliageCells.push_back({{x, y}, static_cast<std::uint32_t>(level.foliage.size()), count, -500.0f, 0.1f});
				for (std::uint32_t i = 0; i < count; ++i)
				{
					gmxmap::Foliage plant{};
					plant.x = random() % gmxmap::FoliagePlaces;
					plant.y = random() % gmxmap::FoliagePlaces;
					plant.z = random() % gmxmap::FoliagePlaces;
					plant.model = random() % level.foliageModels.size();
					level.foliage.push_back(plant);
				}
			}
		}
	}
}

// Against looking at every plant
TEST(PlantIndex, FindsWhatAPlainSearchDoes)
{
	std::mt19937 random(1);
	gmx::level::Level level;
	AddPlants(level, random, {3000, 20, 0, gmx::level::PlantIndex::Crowded, gmx::level::PlantIndex::Crowded - 1});
	const std::vector<float> reach{90.0f, 0.0f, 700.0f};
	gmx::level::PlantIndex index;
	index.Index(level, reach);
	std::uniform_real_distribution<double> at(-36000.0, 36000.0), high(-900.0, 1500.0), part(0.0, 1.0);
	std::size_t total = 0;
	for (int i = 0; i < 4000; ++i)
	{
		const double most = i % 50 == 0 ? 40000.0 : 1500.0;
		Vector3d middle{at(random), at(random), high(random)};
		// on the squares' edges too
		if (i % 4 == 0)
			middle.x = std::round(middle.x / 1024.0) * 1024.0;
		if (i % 8 == 0)
			middle.y = std::round(middle.y / 1024.0) * 1024.0;
		const Vector3d half{part(random) * most, part(random) * most, part(random) * 300.0};
		const gmx::partition::Bounds box{middle - half, middle + half};
		std::vector<int> found(level.foliage.size());
		index.ForEachNear(level, box, [&](const gmxmap::FoliageCell&, const gmxmap::Foliage& plant, float each) {
			EXPECT_EQ(each, reach[plant.model]);
			++found[static_cast<std::size_t>(&plant - level.foliage.data())];
		});
		for (const auto& cell : level.foliageCells)
		{
			for (auto p = cell.first; p < cell.first + cell.count; ++p)
			{
				const auto& plant = level.foliage[p];
				double origin[3];
				gmxmap::FoliageOrigin(cell, plant, origin);
				const double r = reach[plant.model];
				bool reached = r > 0.0;
				for (std::size_t axis = 0; axis < 3; ++axis)
					reached = reached && origin[axis] - r <= box.max[axis] && origin[axis] + r >= box.min[axis];
				ASSERT_EQ(found[p], reached ? 1 : 0) << "box " << i << " plant " << p;
				total += reached;
			}
		}
	}
	EXPECT_GT(total, 10000u);
}

TEST(PlantIndex, NoSolidPlants)
{
	std::mt19937 random(2);
	gmx::level::Level level;
	AddPlants(level, random, {500});
	gmx::level::PlantIndex index;
	index.Index(level, {0.0f, 0.0f, 0.0f});
	index.ForEachNear(level, {{-1e6, -1e6, -1e6}, {1e6, 1e6, 1e6}}, [](const auto&, const auto&, float) { ADD_FAILURE(); });
}
