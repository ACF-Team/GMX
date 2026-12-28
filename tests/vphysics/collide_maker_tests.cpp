#include "gmx/vphysics/collide_maker.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <future>
#include <latch>
#include <map>
#include <optional>
#include <random>
#include <set>
#include <tuple>

#if defined(_WIN32)
#include "gmx/platform/windows/pe_image.h"
#include "gmx/vphysics/level_physics_sites.h"
#include "gmx/vphysics/polysoup.h"
#include "vphysics/game_vphysics.h"
#endif

using namespace gmx::vphysics;
using namespace std::chrono_literals;

namespace
{
	/// Collides that are only counted
	struct Pretend
	{
		std::mutex mutex;
		std::set<void*> alive;
		std::set<void*> used;
		std::atomic<int> made = 0;
		std::atomic<int> wrong = 0;
		std::thread::id mainThread = std::this_thread::get_id();

		void* New()
		{
			auto* collide = new int(++made);
			std::scoped_lock lock(mutex);
			alive.insert(collide);
			return collide;
		}

		bool Alive(void* collide)
		{
			std::scoped_lock lock(mutex);
			return alive.contains(collide);
		}

		CollideMaker::Host Host()
		{
			return {
				.used = [this](void* collide) {
					wrong += std::this_thread::get_id() != mainThread;
					return used.contains(collide);
				},
				.destroy = [this](void* collide) {
					wrong += std::this_thread::get_id() != mainThread;
					std::scoped_lock lock(mutex);
					wrong += alive.erase(collide) != 1;
					delete static_cast<int*>(collide);
				},
			};
		}
	};

	CollideMaker::Handle Counted(CollideMaker& maker, Pretend& pretend)
	{
		return maker.Get([&](std::size_t& cost) { cost = 3; return pretend.New(); });
	}

	/// Up to a while, for a worker to get there
	template <class Fn>
	bool Soon(Fn&& done)
	{
		for (int i = 0; i < 5000 && !done(); ++i)
			std::this_thread::sleep_for(1ms);
		return done();
	}
}

TEST(CollideMaker, ThreadsOption)
{
	const auto left = CollisionThreads(std::nullopt);
	EXPECT_EQ(CollisionThreads("-1"), left);
	for (const auto* wrong : {"", "two", "1.5", "2x", "-3", "99999999999", " 1"})
		EXPECT_EQ(CollisionThreads(wrong), left) << wrong;
	EXPECT_EQ(CollisionThreads("0"), 0u);
#if defined(_WIN32)
	EXPECT_EQ(left, 1u);
	EXPECT_EQ(CollisionThreads("1"), 1u);
	EXPECT_EQ(CollisionThreads("3"), 3u);
#else
	EXPECT_EQ(CollisionThreads("3"), 0u);
#endif
}

TEST(CollideMaker, WithoutWorkersOnlyWhatsNeeded)
{
	Pretend pretend;
	CollideMaker maker(pretend.Host(), 0);
	auto a = Counted(maker, pretend), b = Counted(maker, pretend);
	maker.Want(0, {a, b});
	std::this_thread::sleep_for(5ms);
	EXPECT_EQ(pretend.made, 0);
	maker.Need(a);
	maker.Need(a);
	EXPECT_TRUE(a->Made());
	EXPECT_FALSE(b->Made());
	EXPECT_EQ(a->Cost(), 3u);
	EXPECT_EQ(pretend.made, 1);
	a.reset();
	b.reset();
	maker.FreeUnused();
	EXPECT_TRUE(pretend.alive.empty());
}

TEST(CollideMaker, NearestFirst)
{
	Pretend pretend;
	CollideMaker maker(pretend.Host(), 1);
	std::latch started(1), go(1);
	auto first = maker.Get([&](std::size_t&) { started.count_down(); go.wait(); return pretend.New(); });
	maker.Want(0, {first});
	started.wait();
	std::vector<int> order;
	std::vector<CollideMaker::Handle> wanted;
	for (int i = 0; i < 5; ++i)
		wanted.push_back(maker.Get([&, i](std::size_t&) { order.push_back(i); return pretend.New(); }));
	maker.Want(0, wanted);
	go.count_down();
	ASSERT_TRUE(Soon([&] { return wanted[0]->Made(); }));
	EXPECT_EQ(order, (std::vector{4, 3, 2, 1, 0}));
}

TEST(CollideMaker, NeededWhileQueuedIsMadeHere)
{
	Pretend pretend;
	CollideMaker maker(pretend.Host(), 1);
	std::latch started(1), go(1);
	auto first = maker.Get([&](std::size_t&) { started.count_down(); go.wait(); return pretend.New(); });
	std::thread::id madeOn;
	auto second = maker.Get([&](std::size_t&) { madeOn = std::this_thread::get_id(); return pretend.New(); });
	maker.Want(0, {second, first});
	started.wait();
	maker.Need(second);
	EXPECT_EQ(madeOn, std::this_thread::get_id());
	go.count_down();
	maker.Cancel(0);
	EXPECT_EQ(pretend.made, 2);
	auto counts = maker.TakeCounts();
	EXPECT_EQ(counts.here, 1u);
	EXPECT_EQ(counts.byWorkers, 1u);
}

TEST(CollideMaker, NeededWhileBeingMadeIsWaitedFor)
{
	Pretend pretend;
	CollideMaker maker(pretend.Host(), 1);
	std::latch started(1);
	auto collide = maker.Get([&](std::size_t&) { started.count_down(); std::this_thread::sleep_for(20ms); return pretend.New(); });
	maker.Want(0, {collide});
	started.wait();
	maker.Need(collide);
	EXPECT_TRUE(collide->Made());
	EXPECT_TRUE(collide->Get());
	EXPECT_EQ(pretend.made, 1);
	EXPECT_EQ(maker.TakeCounts().waits, 1u);
}

TEST(CollideMaker, LetGoWhileQueuedIsNeverMade)
{
	Pretend pretend;
	CollideMaker maker(pretend.Host(), 1);
	std::latch started(1), go(1);
	auto first = maker.Get([&](std::size_t&) { started.count_down(); go.wait(); return pretend.New(); });
	auto second = Counted(maker, pretend);
	maker.Want(0, {second, first});
	started.wait();
	maker.Want(0, {});
	second.reset();
	go.count_down();
	maker.Cancel(0);
	EXPECT_EQ(pretend.made, 1);
}

TEST(CollideMaker, LetGoWhileBeingMadeIsFreed)
{
	Pretend pretend;
	CollideMaker maker(pretend.Host(), 1);
	std::latch started(1), go(1);
	auto level = std::make_shared<int>(1);
	auto collide = maker.Get({.level = level}, [&, level](std::size_t&) { started.count_down(); go.wait(); return pretend.New(); });
	maker.Want(0, {collide});
	started.wait();
	collide.reset();
	auto letGo = std::async(std::launch::async, [&] { std::this_thread::sleep_for(5ms); go.count_down(); });
	maker.Cancel(0);
	// the level is this thread's again
	EXPECT_EQ(level.use_count(), 1);
	EXPECT_EQ(pretend.alive.size(), 1u);
	maker.FreeUnused();
	EXPECT_TRUE(pretend.alive.empty());
}

TEST(CollideMaker, BothSidesShareAKey)
{
	Pretend pretend;
	CollideMaker maker(pretend.Host(), 1);
	auto level = std::make_shared<int>(1), other = std::make_shared<int>(1);
	auto make = [&](std::size_t&) { return pretend.New(); };
	CollideKey key{level, CollideKey::Kind::Sweep, {1, 2, 3}};
	auto server = maker.Get(key, make), client = maker.Get(key, make);
	EXPECT_EQ(server, client);
	EXPECT_NE(server, maker.Get({level, CollideKey::Kind::Mesh, {1, 2, 3}}, make));
	EXPECT_NE(server, maker.Get({level, CollideKey::Kind::Sweep, {1, 2, 4}}, make));
	EXPECT_NE(server, maker.Get({other, CollideKey::Kind::Sweep, {1, 2, 3}}, make));
	maker.Want(0, {server});
	maker.Want(1, {client});
	maker.Need(client);
	EXPECT_EQ(pretend.made, 1);
	maker.Cancel(0);
	maker.Cancel(1);
	pretend.used.insert(server->Get());
	server.reset();
	maker.FreeUnused();
	EXPECT_EQ(pretend.alive.size(), 1u);
	client.reset();
	maker.FreeUnused();
	EXPECT_EQ(pretend.alive.size(), 1u) << "an object is still made from it";
	pretend.used.clear();
	maker.FreeUnused();
	EXPECT_TRUE(pretend.alive.empty());
	EXPECT_EQ(level.use_count(), 2) << "only this test's and its key's";
	auto again = maker.Get(key, make);
	EXPECT_FALSE(again->Made());
}

/// Two sides at random: whatever happens each collide is made once at most, freed once on this thread, and none is left
TEST(CollideMaker, AtRandom)
{
	for (std::size_t workers : {0, 1, 2, 5})
	{
		Pretend pretend;
		auto level = std::make_shared<int>(1);
		{
			CollideMaker maker(pretend.Host(), workers);
			std::mt19937 random(static_cast<unsigned>(workers) + 11);
			std::array<std::map<int, CollideMaker::Handle>, 2> has;
			std::map<int, void*> inWorld[2];
			for (int turn = 0; turn < 40000; ++turn)
			{
				const auto side = random() % 2;
				auto& mine = has[side];
				const int which = static_cast<int>(random() % 200);
				switch (random() % 8)
				{
				case 0:
				case 1:
				case 2:
				{
					auto& handle = mine[which];
					if (!handle)
						handle = maker.Get({level, CollideKey::Kind::Ground, {which}}, [&, which, level, spin = random() % 400](std::size_t& cost) {
							for (volatile unsigned i = 0; i < spin; i = i + 1)
								;
							cost = static_cast<std::size_t>(which);
							return which % 17 ? pretend.New() : nullptr;
						});
					break;
				}
				case 3:
				{
					std::vector<CollideMaker::Handle> order;
					for (const auto& [index, handle] : mine)
						order.push_back(handle);
					std::ranges::shuffle(order, random);
					maker.Want(side, std::move(order));
					break;
				}
				case 4:
				case 5:
					if (auto found = mine.find(which); found != mine.end())
					{
						maker.Need(found->second);
						ASSERT_TRUE(found->second->Made());
						ASSERT_EQ(found->second->Cost(), static_cast<std::size_t>(which));
						if (auto* collide = found->second->Get())
						{
							ASSERT_TRUE(pretend.Alive(collide));
							inWorld[side][which] = collide;
						}
					}
					break;
				case 6:
					mine.erase(which);
					break;
				case 7:
					if (random() % 50 == 0)
					{
						maker.Cancel(side);
						mine.clear();
						inWorld[side].clear();
					}
					else
						inWorld[side].erase(which);
					break;
				}
				if (turn % 5 == 0)
				{
					pretend.used.clear();
					for (const auto& there : inWorld)
						for (const auto& [index, collide] : there)
							pretend.used.insert(collide);
					maker.FreeUnused();
				}
			}
			for (auto& mine : has)
				mine.clear();
			pretend.used.clear();
		}
		EXPECT_EQ(pretend.wrong, 0);
		EXPECT_TRUE(pretend.alive.empty()) << workers << " workers";
		EXPECT_EQ(level.use_count(), 1);
	}
}

/// Gone with much still wanted, over and over
TEST(CollideMaker, StopsWithWorkLeft)
{
	std::mt19937 random(3);
	for (int turn = 0; turn < 300; ++turn)
	{
		Pretend pretend;
		{
			CollideMaker maker(pretend.Host(), 1 + turn % 3);
			std::vector<CollideMaker::Handle> order;
			for (int i = 0; i < 200; ++i)
				order.push_back(Counted(maker, pretend));
			maker.Want(turn % 2, std::move(order));
			for (volatile unsigned i = 0; i < random() % 20000; i = i + 1)
				;
		}
		ASSERT_TRUE(pretend.alive.empty());
		ASSERT_EQ(pretend.wrong, 0);
	}
}

#if defined(_WIN32)
namespace
{
	using Triangle = std::array<Vector3f, 3>;

	/// Ground, walls and loose triangles, thin and tiny ones among them, near their corner and far from it
	std::vector<Triangle> RandomSoup(std::mt19937& random)
	{
		std::uniform_real_distribution<float> unit(-1.0f, 1.0f);
		std::vector<Triangle> soup;
		const Vector3f at{unit(random) * 8000.0f, unit(random) * 8000.0f, unit(random) * 2000.0f};
		const int kind = static_cast<int>(random() % 4);
		if (kind == 0)
		{
			const int side = 1 + static_cast<int>(random() % 20);
			const float cell = 8.0f + (unit(random) + 1.0f) * 200.0f;
			std::vector<float> heights;
			for (int i = 0; i < (side + 1) * (side + 1); ++i)
				heights.push_back(random() % 3 ? unit(random) * cell : 0.0f);
			auto point = [&](int x, int y) { return Vector3f{at.x + x * cell, at.y + y * cell, at.z + heights[static_cast<std::size_t>(y * (side + 1) + x)]}; };
			for (int y = 0; y < side; ++y)
			{
				for (int x = 0; x < side; ++x)
				{
					soup.push_back({point(x, y), point(x + 1, y + 1), point(x + 1, y)});
					soup.push_back({point(x, y), point(x, y + 1), point(x + 1, y + 1)});
				}
			}
			return soup;
		}
		const float spread = kind == 1 ? 2000.0f : kind == 2 ? 100.0f : 1.0f;
		auto around = [&](const Vector3f& middle, float reach) {
			return Vector3f{middle.x + unit(random) * reach, middle.y + unit(random) * reach, middle.z + unit(random) * reach};
		};
		for (int i = 0, count = 1 + static_cast<int>(random() % 300); i < count; ++i)
		{
			const auto middle = around(at, spread);
			auto a = around(middle, spread * 0.1f), b = around(middle, spread * 0.1f), c = around(middle, spread * 0.1f);
			// nearly in a line
			if (random() % 4 == 0)
				c = {a.x + (b.x - a.x) * 0.5f, a.y + (b.y - a.y) * 0.5f, a.z + (b.z - a.z) * 0.5f + unit(random) * 0.1f};
			soup.push_back({a, b, c});
		}
		return soup;
	}

	void* CollideOf(const std::vector<Triangle>& triangles)
	{
		Polysoup soup(PhysicsInterfaces().collision);
		for (const auto& triangle : triangles)
			soup.Add(triangle[0], triangle[1], triangle[2]);
		return soup.Collide();
	}

	std::vector<char> HullBytes(unsigned seed)
	{
		std::mt19937 random(seed);
		std::array<Vector3f, 24> points;
		std::array<Vector3f*, 24> pointers;
		for (std::size_t i = 0; i < points.size(); ++i)
		{
			points[i] = {float(random() % 97), float(random() % 89), float(random() % 83)};
			pointers[i] = &points[i];
		}
		auto* collision = PhysicsInterfaces().collision;
		void* convex = Virtual<void* (*)(void*, Vector3f**, int)>(collision, *sites::ConvexFromVertsSlot.Get())(collision, pointers.data(), 24);
		void* hull = Virtual<void* (*)(void*, void**, int)>(collision, *sites::ConvertConvexToCollideSlot.Get())(collision, &convex, 1);
		auto bytes = test::BytesOf(hull);
		test::DestroyCollide(hull);
		return bytes;
	}

	/// IVP's random numbers' seed: imul eax, [seed], 75 (vphysics.dll 0x18007d5c0 in 2026.09.17)
	std::uint32_t* RandomSeed()
	{
		auto code = gmx::platform::windows::ImageFromBase(GetModuleHandleW(L"vphysics.dll"), "vphysics.dll").code;
		const auto* bytes = reinterpret_cast<const std::uint8_t*>(code.data());
		for (std::size_t i = 0; i + 7 < code.size(); ++i)
		{
			if (bytes[i] != 0x6B || bytes[i + 1] != 0x05 || bytes[i + 6] != 75)
				continue;
			std::int32_t offset = 0;
			std::memcpy(&offset, bytes + i + 2, 4);
			return reinterpret_cast<std::uint32_t*>(const_cast<std::uint8_t*>(bytes + i + 7 + offset));
		}
		return nullptr;
	}

	class SoupsOnWorkers : public testing::Test
	{
	protected:
		void SetUp() override
		{
			if (!test::LoadGameVphysics())
				GTEST_SKIP() << "no vphysics.dll";
			patched_.emplace();
			ASSERT_TRUE(*patched_);
			std::mt19937 random(5);
			for (int i = 0; i < 1500; ++i)
			{
				soups_.push_back(RandomSoup(random));
				auto* collide = CollideOf(soups_.back());
				want_.push_back(collide ? test::BytesOf(collide) : std::vector<char>());
				if (collide)
					test::DestroyCollide(collide);
			}
		}

		static CollideMaker::Host Host()
		{
			return {.used = [](void*) { return false; }, .destroy = [](void* collide) { test::DestroyCollide(collide); }};
		}

		std::vector<CollideMaker::Handle> Handles(CollideMaker& maker) const
		{
			std::vector<CollideMaker::Handle> handles;
			for (const auto& soup : soups_)
				handles.push_back(maker.Get([&soup](std::size_t&) { return CollideOf(soup); }));
			return handles;
		}

		void ExpectSame(const std::vector<CollideMaker::Handle>& handles) const
		{
			int different = 0;
			for (std::size_t i = 0; i < handles.size(); ++i)
			{
				auto* collide = handles[i]->Get();
				different += (collide ? test::BytesOf(collide) : std::vector<char>()) != want_[i];
			}
			EXPECT_EQ(different, 0);
		}

		std::optional<test::PatchedPolysoups> patched_;
		std::vector<std::vector<Triangle>> soups_;
		std::vector<std::vector<char>> want_;
	};
}

TEST_F(SoupsOnWorkers, SameBytes)
{
	for (std::size_t workers : {1, 2, 4})
	{
		CollideMaker maker(Host(), workers);
		auto handles = Handles(maker);
		maker.Want(0, handles);
		// this thread makes some of them, or waits
		for (std::size_t i = 0; i < handles.size(); i += 3)
			maker.Need(handles[i]);
		ASSERT_TRUE(Soon([&] { return std::ranges::all_of(handles, [](const auto& handle) { return handle->Made(); }); }));
		ExpectSame(handles);
		EXPECT_GT(maker.TakeCounts().byWorkers, 100u);
	}
}

TEST_F(SoupsOnWorkers, SameWhileThisThreadSimulates)
{
	std::vector<std::vector<char>> hulls;
	for (unsigned i = 0; i < 50; ++i)
		hulls.push_back(HullBytes(i));
	constexpr int CreateEnvironmentSlot = 5, SetGravitySlot = 3, CreatePolyObjectSlot = 7, WakeSlot = 24;
	auto* physics = PhysicsInterfaces().physics;
	auto* collision = PhysicsInterfaces().collision;
	const Vector3f low{-20, -20, -20}, high{20, 20, 20}, floorLow{-900, -900, -20}, floorHigh{900, 900, 0}, none{}, gravity{0, 0, -600};
	auto box = [&](const Vector3f& mins, const Vector3f& maxs) {
		return Virtual<void* (*)(void*, const Vector3f*, const Vector3f*)>(collision, PhysicsSlots().bBoxToCollide)(collision, &mins, &maxs);
	};
	auto* cube = box(low, high);
	auto* ground = box(floorLow, floorHigh);
	// cubes dropped on each other: where they are after some steps
	auto* seed = RandomSeed();
	ASSERT_TRUE(seed);
	auto drop = [&](auto&& each) {
		*seed = 1;
		auto* environment = Virtual<void* (*)(void*)>(physics, CreateEnvironmentSlot)(physics);
		Virtual<void (*)(void*, const Vector3f&)>(environment, SetGravitySlot)(environment, gravity);
		ObjectParams params{.mass = 50.0f};
		Virtual<CreatePolyObjectFn>(environment, PhysicsSlots().createPolyObjectStatic)(environment, ground, 0, &none, &none, &params);
		std::vector<void*> cubes;
		for (int i = 0; i < 40; ++i)
		{
			const Vector3f at{float(i % 6 * 45 - 120), float(i / 6 % 5 * 45 - 100), float(60 + i / 30 * 50 + i)};
			cubes.push_back(Virtual<CreatePolyObjectFn>(environment, CreatePolyObjectSlot)(environment, cube, 0, &at, &none, &params));
			Virtual<void (*)(void*)>(cubes.back(), WakeSlot)(cubes.back());
		}
		for (int i = 0; i < 100; ++i)
		{
			Virtual<void (*)(void*, float)>(environment, PhysicsSlots().simulate)(environment, 0.015f);
			each();
		}
		std::vector<Vector3f> places;
		constexpr int GetPositionSlot = 47;
		for (auto* object : cubes)
		{
			Vector3f place{}, angles{};
			Virtual<void (*)(void*, Vector3f*, Vector3f*)>(object, GetPositionSlot)(object, &place, &angles);
			places.push_back(place);
		}
		Virtual<void (*)(void*, void*)>(physics, PhysicsSlots().destroyEnvironment)(physics, environment);
		return places;
	};
	const auto alone = drop([] {});
	EXPECT_LT(alone[0].z, 60.0f);
	const auto again = drop([] {});
	ASSERT_EQ(std::memcmp(again.data(), alone.data(), alone.size() * sizeof(Vector3f)), 0) << "the drop doesn't repeat itself";
	for (std::size_t workers : {1, 2, 4})
	{
		CollideMaker maker(Host(), workers);
		auto handles = Handles(maker);
		maker.Want(0, handles);
		unsigned hull = 0;
		int differentHulls = 0;
		do
		{
			const auto beside = drop([&] {
				differentHulls += HullBytes(hull % 50) != hulls[hull % 50];
				++hull;
			});
			ASSERT_EQ(std::memcmp(beside.data(), alone.data(), alone.size() * sizeof(Vector3f)), 0);
		} while (!std::ranges::all_of(handles, [](const auto& handle) { return handle->Made(); }));
		EXPECT_EQ(differentHulls, 0);
		ExpectSame(handles);
	}
	test::DestroyCollide(cube);
	test::DestroyCollide(ground);
}

/// A write to vphysics' own memory by a worker crashes here
TEST_F(SoupsOnWorkers, NothingSharedIsWritten)
{
	auto* module = GetModuleHandleW(L"vphysics.dll");
	auto* base = reinterpret_cast<std::byte*>(module);
	const auto* headers = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
	const auto* section = IMAGE_FIRST_SECTION(headers);
	CollideMaker maker(Host(), 3);
	auto handles = Handles(maker);
	// each thread's start is written there
	maker.Want(0, {handles.back()});
	std::this_thread::sleep_for(50ms);
	std::vector<std::tuple<void*, std::size_t, DWORD>> writable;
	for (int i = 0; i < headers->FileHeader.NumberOfSections; ++i)
	{
		if (!(section[i].Characteristics & IMAGE_SCN_MEM_WRITE))
			continue;
		auto& [address, size, old] = writable.emplace_back(base + section[i].VirtualAddress, section[i].Misc.VirtualSize, DWORD(0));
		ASSERT_TRUE(VirtualProtect(address, size, PAGE_READONLY, &old));
	}
	EXPECT_FALSE(writable.empty());
	maker.Want(0, handles);
	const bool all = Soon([&] { return std::ranges::all_of(handles, [](const auto& handle) { return handle->Made(); }); });
	for (auto& [address, size, old] : writable)
		VirtualProtect(address, size, old, &old);
	EXPECT_TRUE(all);
	ExpectSame(handles);
}
#endif
