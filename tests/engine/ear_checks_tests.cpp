#include "gmx/engine/ear_checks.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>

namespace
{
	using Players = std::array<std::uint32_t, 8>;

	struct Listener
	{
		gmx::engine::EarChecks checks;
		int searches = 0;

		/// The engine's search clears the set, then fills in who it found
		void Play(Players& players)
		{
			checks.Everyone(players.data(), players.size(), [&] {
				++searches;
				players = {0b101};
			});
		}
	};

	bool Everyone(const Players& players)
	{
		return std::ranges::all_of(players, [](std::uint32_t word) { return word == 0xFFFFFFFFu; });
	}
}

TEST(EarChecks, EveryoneHearsEverything)
{
	Listener listener;
	for (int frame = 0; frame < 3; ++frame)
	{
		listener.checks.BeginFrame();
		for (int i = 0; i < 100; ++i)
		{
			Players players{0xDEADBEEF, 1, 2, 3};
			listener.Play(players);
			ASSERT_TRUE(Everyone(players));
		}
		listener.checks.EndFrame();
		EXPECT_EQ(listener.searches, frame + 1);
	}
}

TEST(EarChecks, SearchesEveryTimeOutsideTheServersFrame)
{
	Listener listener;
	Players players{};
	for (int i = 0; i < 3; ++i)
		listener.Play(players);
	EXPECT_EQ(listener.searches, 3);

	listener.checks.BeginFrame();
	listener.Play(players);
	listener.Play(players);
	listener.checks.EndFrame();
	EXPECT_EQ(listener.searches, 4);

	for (int i = 0; i < 3; ++i)
		listener.Play(players);
	EXPECT_EQ(listener.searches, 7);
	EXPECT_TRUE(Everyone(players));
}

TEST(EarChecks, NoSetToFillIsTheEnginesToHandle)
{
	Listener listener;
	int searches = 0;
	listener.checks.BeginFrame();
	for (int i = 0; i < 3; ++i)
		listener.checks.Everyone(nullptr, 8, [&] { ++searches; });
	EXPECT_EQ(searches, 3);
}

TEST(EarChecks, OnlyFillsTheSet)
{
	gmx::engine::EarChecks checks;
	std::array<std::uint32_t, 10> memory{};
	checks.Everyone(memory.data() + 1, 8, [] {});
	EXPECT_EQ(memory.front(), 0u);
	EXPECT_EQ(memory.back(), 0u);
	EXPECT_TRUE(std::all_of(memory.begin() + 1, memory.end() - 1, [](std::uint32_t word) { return word == 0xFFFFFFFFu; }));
}
