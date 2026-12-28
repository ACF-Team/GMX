#include "gmx/engine/trace_memo.h"

#include <gtest/gtest.h>

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <memory>
#include <random>

namespace
{
	using Memo = gmx::engine::TraceMemo<8>;
	using gmx::engine::WorldRay;

	Memo::Trace TraceOf(std::uint64_t value)
	{
		return std::bit_cast<Memo::Trace>(value);
	}

	WorldRay RayAt(double x)
	{
		WorldRay ray;
		ray.start = {x, 2.0, 3.0};
		ray.delta = {0.0, 0.0, -100.0};
		ray.mask = 1;
		return ray;
	}
}

TEST(TraceMemo, GivesBackWhatItKept)
{
	Memo memo;
	std::shared_ptr<const void> map = std::make_shared<int>(1);
	const auto ray = RayAt(1.0);
	EXPECT_EQ(memo.Find(map, ray), nullptr);
	memo.Keep(map, ray, TraceOf(7).data());
	const auto* known = memo.Find(map, ray);
	ASSERT_NE(known, nullptr);
	EXPECT_EQ(*known, TraceOf(7));
	memo.Keep(map, ray, TraceOf(8).data());
	EXPECT_EQ(*memo.Find(map, ray), TraceOf(8));
}

TEST(TraceMemo, AnyOtherRayIsAnotherOne)
{
	Memo memo;
	std::shared_ptr<const void> map = std::make_shared<int>(1);
	const auto ray = RayAt(1.0);
	memo.Keep(map, ray, TraceOf(7).data());
	using Bytes = std::array<std::byte, sizeof(WorldRay)>;
	for (std::size_t bit = 0; bit < sizeof(WorldRay) * 8; ++bit)
	{
		auto bytes = std::bit_cast<Bytes>(ray);
		bytes[bit / 8] ^= std::byte{1} << (bit % 8);
		EXPECT_EQ(memo.Find(map, std::bit_cast<WorldRay>(bytes)), nullptr) << "bit " << bit;
	}
	EXPECT_NE(memo.Find(map, ray), nullptr);
}

TEST(TraceMemo, AnotherMapKnowsNothing)
{
	Memo memo;
	const auto ray = RayAt(1.0);
	std::shared_ptr<const void> first = std::make_shared<int>(1), second = std::make_shared<int>(2);
	memo.Keep(first, ray, TraceOf(7).data());
	EXPECT_EQ(memo.Find(second, ray), nullptr);
	EXPECT_EQ(memo.Find(nullptr, ray), nullptr);
	EXPECT_NE(memo.Find(first, ray), nullptr);
	memo.Keep(second, RayAt(2.0), TraceOf(8).data());
	EXPECT_EQ(memo.Find(second, ray), nullptr);
	EXPECT_EQ(memo.Find(first, ray), nullptr);
	EXPECT_NE(memo.Find(second, RayAt(2.0)), nullptr);
}

TEST(TraceMemo, AMapAtAGoneOnesAddressKnowsNothing)
{
	Memo memo;
	const auto ray = RayAt(1.0);
	int address = 0;
	auto map = [&] { return std::shared_ptr<const void>(&address, [](const void*) {}); };
	{
		auto first = map();
		memo.Keep(first, ray, TraceOf(7).data());
		EXPECT_NE(memo.Find(first, ray), nullptr);
	}
	EXPECT_EQ(memo.Find(map(), ray), nullptr);
}

TEST(TraceMemo, DoesntKeepTheMap)
{
	Memo memo;
	auto map = std::make_shared<int>(1);
	std::weak_ptr<int> watch = map;
	memo.Keep(map, RayAt(1.0), TraceOf(7).data());
	map.reset();
	EXPECT_TRUE(watch.expired());
}

TEST(TraceMemo, NeverGivesAnotherRaysTrace)
{
	// far more rays than places, asked for in any order
	Memo memo;
	std::shared_ptr<const void> map = std::make_shared<int>(1);
	std::mt19937_64 random(5);
	std::map<int, std::uint64_t> kept;
	int known = 0;
	for (std::uint64_t i = 0; i < 200000; ++i)
	{
		const int which = static_cast<int>(random() % 5000);
		const auto ray = RayAt(which * 0.25 - 600.0);
		if (const auto* trace = memo.Find(map, ray))
		{
			++known;
			ASSERT_EQ(*trace, TraceOf(kept.at(which)));
		}
		else
		{
			kept[which] = i;
			memo.Keep(map, ray, TraceOf(i).data());
		}
	}
	EXPECT_GT(known, 10000);
}

TEST(TraceMemo, SpreadsRaysOverItsPlaces)
{
	// rays that differ only a little, half as many as it has places
	for (int kind = 0; kind < 4; ++kind)
	{
		Memo memo;
		std::shared_ptr<const void> map = std::make_shared<int>(1);
		auto rayAt = [&](int i) {
			auto ray = RayAt(1.0);
			switch (kind)
			{
			case 0: ray.start.x = i; break;
			case 1: ray.delta.z = 1e9 + i * 1e-3; break;
			case 2: ray.extents[2] = static_cast<float>(i) * 0.5f; break;
			default: ray.mask = static_cast<std::uint32_t>(i); break;
			}
			return ray;
		};
		constexpr int Count = static_cast<int>(Memo::Places) / 2;
		for (int i = 0; i < Count; ++i)
			memo.Keep(map, rayAt(i), TraceOf(1).data());
		int known = 0;
		for (int i = 0; i < Count; ++i)
			known += memo.Find(map, rayAt(i)) != nullptr;
		// about 79% by chance
		EXPECT_GT(known, Count * 7 / 10) << "kind " << kind;
	}
}

TEST(TraceMemo, NaNIsFoundAgainByItsBits)
{
	Memo memo;
	std::shared_ptr<const void> map = std::make_shared<int>(1);
	const auto ray = RayAt(std::numeric_limits<double>::quiet_NaN());
	memo.Keep(map, ray, TraceOf(7).data());
	EXPECT_NE(memo.Find(map, ray), nullptr);
}
