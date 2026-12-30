#include "gmx/client/near_lamps.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <set>

using namespace gmx;
using namespace gmx::client;
using math::Vector3d;

namespace
{
	/// What's lit of the street's one kind
	constexpr GmxLampAmount All[] = {{1.0f, 1.0f}}, Few[] = {{0.0001f, 1.0f}};

	/// A street along x with a lamp every so often on both sides, all numbers alike
	std::shared_ptr<LightAbove::Lamps> Street(int count, double apart)
	{
		auto lamps = std::make_shared<LightAbove::Lamps>();
		constexpr unsigned High = 494;
		GmxLampKind kind{};
		kind.light[0] = kind.light[1] = kind.light[2] = 6.0f;
		kind.fadeTo = 2450.0f;
		kind.flux = kind.wallFlux = 1.0f;
		lamps->kinds.push_back(kind);
		lamps->heads.push_back({{1.0f, 1.0f, 1.0f}, 18.0f, 0.5f, 6.0f});
		lamps->headOf.push_back(0);
		lamps->switches.push_back(0);
		for (int side = 0; side < 2; ++side)
		{
			for (int i = 0; i < count; ++i)
				lamps->lamps.push_back({static_cast<float>(i * apart), side ? 500.0f : -500.0f, 0.0f, 100u << 16, High * 4});
			lamps->cells.push_back({{0.0, side ? 0.0 : -16384.0}, {count * apart, side ? 16384.0 : 0.0}, static_cast<unsigned>(side * count), static_cast<unsigned>(count), 2400.0f});
		}
		return lamps;
	}

	/// As LampShadows::Draw does
	void DrawFrame(NearLamps& lamps, std::uint64_t frame, std::uint64_t world, std::uint64_t movers)
	{
		for (auto map : lamps.StillToDraw(frame, world, 1))
			lamps.StillDrawn(map, frame, world);
		for (auto map : lamps.MovesToDraw(frame, NearLamps::Most, [](const Vector3d&, double) { return true; }))
			lamps.MovesDrawn(map, frame, movers);
	}
}

TEST(NearLamps, ShadowsComeAndGoSlowlyWhileDriving)
{
	constexpr double Frame = 1.0 / 60.0, Fade = 0.5;
	NearLamps lamps(Street(200, 1600.0));
	auto before = lamps.Places();
	std::set<unsigned> had;
	for (std::uint64_t n = 1; n < 3000; ++n)
	{
		// 3000 units a second
		lamps.Choose({static_cast<double>(n) * 50.0, 0.0, 60.0}, All, NearLamps::Most, Frame);
		const auto& now = lamps.Places();
		for (std::size_t i = 0; i < now.size(); ++i)
		{
			EXPECT_LE(std::abs(now[i].shows - before[i].shows), Frame / Fade + 1e-5);
			// a map goes to another lamp only once nothing shows of it, and shows nothing until it's drawn
			if (now[i].lamp != before[i].lamp)
			{
				EXPECT_LE(before[i].shows, Frame / Fade + 1e-5);
				EXPECT_EQ(now[i].shows, 0.0f);
			}
			EXPECT_TRUE(now[i].still || now[i].shows == 0.0f);
			if (now[i].lamp && now[i].shows >= 1.0f)
				had.insert(*now[i].lamp);
		}
		DrawFrame(lamps, n, 0, 0);
		before = lamps.Places();
	}
	// of the 93 pairs passed nearly every lamp got them in full
	EXPECT_GE(had.size(), 180u);
}

TEST(NearLamps, TheNearestHaveThem)
{
	const auto street = Street(50, 1600.0);
	NearLamps lamps(street);
	const Vector3d eye{40000.0, 0.0, 60.0};
	for (std::uint64_t n = 1; n < 120; ++n)
	{
		lamps.Choose(eye, All, 4, 1.0 / 60.0);
		DrawFrame(lamps, n, 0, 0);
	}
	std::set<double> places;
	for (const auto& place : lamps.Places())
	{
		if (place.lamp)
		{
			EXPECT_EQ(place.shows, 1.0f);
			places.insert(std::abs(lamps.LightOf(*place.lamp).x - eye.x));
		}
	}
	EXPECT_EQ(std::ranges::count_if(lamps.Places(), [](const auto& place) { return place.lamp.has_value(); }), 4);
	EXPECT_LE(*places.rbegin(), 1600.0);
	// none that aren't lit
	for (std::uint64_t n = 120; n < 240; ++n)
		lamps.Choose(eye, Few, 4, 1.0 / 60.0);
	EXPECT_TRUE(std::ranges::none_of(lamps.Places(), [](const auto& place) { return place.lamp.has_value(); }));
	EXPECT_NEAR(lamps.ReachOf(0), 2399.7f, 0.1f);
	EXPECT_EQ(lamps.LightOf(3).z, 494.0);
}

TEST(NearLamps, WhatStandsStillIsDrawnOnce)
{
	NearLamps lamps(Street(50, 1600.0));
	int still = 0, moves = 0;
	auto run = [&](std::uint64_t from, std::uint64_t to, std::uint64_t world, auto movers) {
		still = moves = 0;
		for (auto n = from; n < to; ++n)
		{
			lamps.Choose({40000.0, 0.0, 60.0}, All, NearLamps::Most, 1.0 / 60.0);
			const auto first = lamps.StillToDraw(n, world, 1);
			EXPECT_LE(first.size(), 1u);
			for (auto map : first)
				lamps.StillDrawn(map, n, world);
			still += static_cast<int>(first.size());
			for (auto map : lamps.MovesToDraw(n, NearLamps::Most, [](const Vector3d&, double) { return true; }))
			{
				lamps.MovesDrawn(map, n, movers(n));
				++moves;
			}
		}
	};
	auto nothing = [](std::uint64_t) { return std::uint64_t{0}; };
	run(1, 100, 0, nothing);
	EXPECT_EQ(still, 8);
	// looked for less and less often
	run(100, 180, 0, nothing);
	EXPECT_EQ(still, 0);
	EXPECT_LE(moves, 8 * 11);
	// the world changed: every map again, one a frame
	run(180, 200, 1, nothing);
	EXPECT_EQ(still, 8);
	// every frame while something moves
	run(200, 220, 1, [](std::uint64_t n) { return n; });
	run(220, 240, 1, [](std::uint64_t n) { return n; });
	EXPECT_EQ(moves, 8 * 20);
}

TEST(NearLamps, OnlySoManyAFrameHaveWhatMovesDrawn)
{
	NearLamps lamps(Street(50, 1600.0));
	const Vector3d eye{40000.0, 0.0, 60.0};
	std::array<std::uint64_t, NearLamps::Most> last{};
	std::array<int, NearLamps::Most> times{};
	std::uint64_t longest = 0;
	for (std::uint64_t n = 1; n < 400; ++n)
	{
		lamps.Choose(eye, All, NearLamps::Most, 1.0 / 60.0);
		for (auto map : lamps.StillToDraw(n, 0, 1))
			lamps.StillDrawn(map, n, 0);
		const auto maps = lamps.MovesToDraw(n, 3, [](const Vector3d&, double) { return true; });
		EXPECT_LE(maps.size(), 3u);
		for (auto map : maps)
		{
			lamps.MovesDrawn(map, n, n);
			if (n > 100)
				longest = std::max(longest, n - last[map]);
			last[map] = n;
			++times[map];
		}
	}
	// all get their turn, the ones that light most more often
	EXPECT_LE(longest, 12u);
	const auto& places = lamps.Places();
	const auto best = std::ranges::max_element(places, {}, &NearLamps::Place::worth) - places.begin();
	const auto least = std::ranges::min_element(places, {}, &NearLamps::Place::worth) - places.begin();
	EXPECT_GT(times[static_cast<std::size_t>(best)] * 2, times[static_cast<std::size_t>(least)] * 3);
	// nor those nobody sees
	EXPECT_TRUE(lamps.MovesToDraw(1000, 2, [](const Vector3d&, double) { return false; }).empty());
}

TEST(NearLamps, TheTwoThatLightMostKeepUp)
{
	NearLamps lamps(Street(50, 1600.0));
	constexpr double Frame = 1.0 / 60.0;
	std::array<std::uint64_t, NearLamps::Most> last{};
	std::array<std::uint64_t, NearLamps::Most> longest{};
	// something that takes 10 times what there is for a frame, under every lamp
	double left = 0.0;
	for (std::uint64_t n = 1; n < 2000; ++n)
	{
		lamps.Choose({40000.0, 0.0, 60.0}, All, NearLamps::Most, Frame);
		for (auto map : lamps.StillToDraw(n, 0, 1))
			lamps.StillDrawn(map, n, 0);
		left = std::min(left + 0.3, 0.6);
		for (auto map : lamps.MovesToDraw(n, 3, [](const Vector3d&, double) { return true; }))
		{
			if (left <= 0.0 && !lamps.CantWait(map))
				continue;
			left -= 3.0;
			lamps.MovesDrawn(map, n, n);
			if (n > 300)
				longest[map] = std::max(longest[map], n - last[map]);
			last[map] = n;
		}
	}
	const auto& places = lamps.Places();
	for (std::size_t i = 0; i < places.size(); ++i)
	{
		const auto more = std::ranges::count_if(places, [&](const auto& place) { return place.worth > places[i].worth; });
		if (more < 2)
			EXPECT_LE(longest[i], 3u) << i;
	}
}
