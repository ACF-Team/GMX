#include "gmx/client/entity_lists.h"

#include <gtest/gtest.h>

#include <limits>
#include <list>
#include <map>
#include <random>

using namespace gmx::client;

namespace
{
	/// The game's own (client.dll 0x180214e67 in 2026.12.03)
	void GameSort(std::vector<float>& distances, std::vector<int>& entries)
	{
		const int count = static_cast<int>(entries.size());
		for (int step = 4; step; step >>= 1)
		{
			for (int i = 0; i < count - step; i += step)
			{
				const auto at = static_cast<std::size_t>(i), next = static_cast<std::size_t>(i + step);
				if (!(distances[at] > distances[next]))
					continue;
				std::swap(distances[at], distances[next]);
				std::swap(entries[at], entries[next]);
				i = i == 0 ? -step : i - 2 * step;
			}
		}
	}
}

TEST(EntityLists, SortsLikeTheGame)
{
	std::mt19937 random(1);
	for (int round = 0; round < 4000; ++round)
	{
		const std::size_t count = random() % (round % 40 == 0 ? 900 : 60);
		// few different ones, so many are as far off as each other
		const int different = 1 + static_cast<int>(random() % (round % 3 == 0 ? 4 : 5000));
		std::vector<float> distances;
		for (std::size_t i = 0; i < count; ++i)
			distances.push_back(static_cast<float>(static_cast<int>(random() % static_cast<unsigned>(different)) - different / 2) * 0.37f);
		if (count > 3 && round % 5 == 0)
		{
			distances[random() % count] = -0.0f;
			distances[random() % count] = 0.0f;
			distances[random() % count] = std::numeric_limits<float>::infinity();
		}
		std::vector<int> entries;
		for (std::size_t i = 0; i < count; ++i)
			entries.push_back(static_cast<int>(i));
		auto gameDistances = distances;
		auto gameEntries = entries;
		GameSort(gameDistances, gameEntries);
		ASSERT_TRUE(SortLikeTheGame(std::span(distances), std::span(entries)));
		ASSERT_EQ(entries, gameEntries) << "round " << round << ", " << count;
		ASSERT_EQ(distances, gameDistances);
	}
}

TEST(EntityLists, LeavesWhatCantBeSortedAlone)
{
	std::vector<float> distances{3.0f, std::numeric_limits<float>::quiet_NaN(), 1.0f};
	std::vector<int> entries{0, 1, 2};
	EXPECT_FALSE(SortLikeTheGame(std::span(distances), std::span(entries)));
	EXPECT_EQ(entries, (std::vector{0, 1, 2}));
	EXPECT_EQ(distances[0], 3.0f);
}

TEST(EntityLists, KeepsWhatIsInEachLeaf)
{
	// as the game's own sets, where the newest is first
	std::mt19937 random(2);
	LeafMembers members;
	std::map<int, std::list<std::uint16_t>> game;
	for (int round = 0; round < 20000; ++round)
	{
		const auto member = static_cast<std::uint16_t>(random() % 200);
		members.Remove(member);
		for (auto& [leaf, in] : game)
			in.remove(member);
		if (random() % 4 != 0)
		{
			for (int leaf = static_cast<int>(random() % 40), end = leaf + static_cast<int>(random() % 5); leaf < end; ++leaf)
			{
				members.Add(leaf, member);
				game[leaf].push_front(member);
			}
		}
		if (round % 5000 == 4999)
		{
			members.Clear();
			game.clear();
		}
		const int leaf = static_cast<int>(random() % 45);
		const auto in = members.In(leaf);
		ASSERT_EQ(std::list<std::uint16_t>(in.rbegin(), in.rend()), game[leaf]) << "round " << round;
	}
	EXPECT_TRUE(members.In(-1).empty());
}
