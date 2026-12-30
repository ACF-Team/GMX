#include "gmx/vphysics/buoyancy_patch.h"
#include "gmx/vphysics/level_physics.h"

#include "gmx/engine/liquid_current.h"
#include "gmx/level/level.h"
#include "gmx/vphysics/static_objects.h"
#include "vphysics/game_vphysics.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <memory>
#include <thread>
#include <utility>
#include <vector>

// Things afloat in a map's liquids, in an environment of the game's own vphysics.dll

using namespace gmx;
using namespace gmx::vphysics;
using namespace gmx::vphysics::test;

namespace
{
	constexpr int SetGravitySlot = 3, CreatePolyObjectSlot = 7, WakeSlot = 24, GetPositionSlot = 47, SetVelocitySlot = 49, GetVelocitySlot = 51;

	class LiquidFluids : public testing::Test
	{
	protected:
		static void SetUpTestSuite()
		{
			if (!LoadGameVphysics())
				return;
			auto* props = PhysicsInterfaces().surfaceProps;
			constexpr int ParseSurfaceDataSlot = 1;
			// a file's name is only read once
			for (const auto& [file, text] : {std::pair{"water", "\"water\" { \"density\" \"1000\" \"elasticity\" \"0.1\" \"friction\" \"0.8\" }"},
					 std::pair{"wood", "\"wood\" { \"density\" \"700\" \"elasticity\" \"0.1\" \"friction\" \"0.8\" }"}})
				Virtual<int (*)(void*, const char*, const char*)>(props, ParseSurfaceDataSlot)(props, file, text);
			const auto image = platform::windows::ImageFromBase(GetModuleHandleW(L"vphysics.dll"), "vphysics.dll");
			if (const auto sites = BuoyancySites::Locate(image))
			{
				for (const auto address : {sites->simulate, sites->objectMatrix})
				{
					auto& [code, shipped] = shipped_.emplace_back(reinterpret_cast<std::byte*>(address), std::array<std::byte, 32>{});
					std::memcpy(shipped.data(), code, shipped.size());
				}
				EXPECT_TRUE(BuoyancyPatch().Apply(image));
			}
		}
		// other tests read it as it ships
		static void TearDownTestSuite()
		{
			for (const auto& [code, shipped] : shipped_)
				platform::WriteCode(code, shipped);
			shipped_.clear();
		}

		void SetUp() override
		{
			if (!LoadGameVphysics())
				GTEST_SKIP() << "no vphysics.dll";
			SetClientEnvironment(&client_);
		}

		void TearDown() override
		{
			if (!PhysicsInterfaces().physics)
				return;
			Stop();
			SetClientEnvironment(nullptr);
		}

		void Start(const std::shared_ptr<const level::Level>& level)
		{
			Stop();
			client_ = CreateEnvironment();
			AddWorld(client_, true);
			server_ = CreateEnvironment();
			const Vector3f gravity{0.0f, 0.0f, -600.0f};
			Virtual<void (*)(void*, const Vector3f&)>(server_, SetGravitySlot)(server_, gravity);
			AddWorld(server_, false);
			level::SetCurrentLevel(level);
		}

		void Stop()
		{
			level::SetCurrentLevel(nullptr);
			for (auto** environment : {&server_, &client_})
			{
				if (*environment)
					DestroyEnvironment(*environment);
				*environment = nullptr;
			}
			Update({});
		}

		static void Update(const math::Vector3d& player)
		{
			UpdateLevelPhysics({&player, 1});
			UpdateClientLevelPhysics(player);
		}

		/// A wooden box
		void* Float(const math::Vector3d& at, float half = 24.0f, float mass = 60.0f)
		{
			static std::vector<std::pair<float, void*>> boxes;
			auto box = std::ranges::find(boxes, half, &std::pair<float, void*>::first);
			if (box == boxes.end())
				box = boxes.insert(box, {half, BoxCollide(half)});
			for (int i = 0; i < 40; ++i)
				Update(at);
			auto* props = PhysicsInterfaces().surfaceProps;
			const int wood = Virtual<GetSurfaceIndexFn>(props, PhysicsSlots().getSurfaceIndex)(props, "wood");
			ObjectParams params;
			params.mass = mass;
			params.volume = half * half * half * 8.0f;
			const Vector3f place{static_cast<float>(at.x), static_cast<float>(at.y), static_cast<float>(at.z)};
			const Vector3f zero{};
			auto* object = Virtual<CreatePolyObjectFn>(server_, CreatePolyObjectSlot)(server_, box->second, wood, &place, &zero, &params);
			Virtual<void (*)(void*)>(object, WakeSlot)(object);
			return object;
		}

		static math::Vector3d PlaceOf(void* object)
		{
			Vector3f place{}, angles{};
			Virtual<void (*)(void*, Vector3f*, Vector3f*)>(object, GetPositionSlot)(object, &place, &angles);
			return {place.x, place.y, place.z};
		}

		static math::Vector3d SpeedOf(void* object)
		{
			Vector3f speed{}, turning{};
			Virtual<void (*)(void*, Vector3f*, Vector3f*)>(object, GetVelocitySlot)(object, &speed, &turning);
			return {speed.x, speed.y, speed.z};
		}

		void Run(double seconds, void* object)
		{
			for (int i = 0; i < static_cast<int>(seconds * 66.0); ++i)
			{
				Update(PlaceOf(object));
				Virtual<void (*)(void*, float)>(server_, PhysicsSlots().simulate)(server_, 0.015f);
			}
		}

		/// 600 wide along x from 0 to 8192, falling by slope, flowing by flow
		static std::shared_ptr<level::Level> River(double slope, double flow)
		{
			auto level = std::make_shared<level::Level>();
			level->name = "river";
			level->world.tileSize = 1024.0;
			recipe::LiquidSurface made;
			for (int i = 0; i <= 32; ++i)
			{
				const double x = i * 256.0;
				for (double y : {-300.0, 0.0, 300.0})
					made.corners.push_back({static_cast<float>(x), static_cast<float>(y), static_cast<float>(500.0 - x * slope), 200.0f, {static_cast<float>(flow), 0.0f}, 0.0f, 0.0});
				const auto at = static_cast<std::uint32_t>(i * 3);
				for (std::uint32_t k = 0; i && k < 2; ++k)
				{
					made.triangles.push_back({{at - 3 + k, at + k, at + k + 1}, 0, recipe::NoLiquid, 0});
					made.triangles.push_back({{at - 3 + k, at + k + 1, at - 2 + k}, 0, recipe::NoLiquid, 0});
				}
			}
			level->rivers.Add(0, 0, std::make_shared<liquid::Surface>(std::array{0.0, 0.0, 0.0}, std::move(made)));
			level->liquidBodies.push_back({-1, -1, gmxmap::ContentsWater, 0, 0, 0, 0, 0, flow, 100, 0});
			level->liquidOrder.push_back(0);
			return level;
		}

		static inline std::vector<std::pair<std::byte*, std::array<std::byte, 32>>> shipped_;
		void* server_ = nullptr;
		void* client_ = nullptr;
	};
}

TEST_F(LiquidFluids, WhatsInTwoOfThemIsLiftedOnce)
{
	double rest[2]{};
	int n = 0;
	// in the middle of a piece, and across two of them
	for (const double x : {1536.0, 2048.0})
	{
		Start(River(0.0, 0.0));
		auto* crate = Float({x, 0.0, 505.0});
		Run(8.0, crate);
		double sum = 0.0;
		for (int i = 0; i < 100; ++i)
		{
			Run(0.05, crate);
			sum += PlaceOf(crate).z;
		}
		rest[n++] = sum / 100.0;
		EXPECT_NEAR(PlaceOf(crate).x, x, 1.0);
	}
	EXPECT_NEAR(rest[0], rest[1], 0.5);
	EXPECT_LT(rest[0], 500.0);
	EXPECT_GT(rest[0], 480.0);
}

TEST_F(LiquidFluids, RiversCarryAcrossTheirPieces)
{
	Start(River(0.0, 100.0));
	auto* crate = Float({300.0, 0.0, 495.0});
	double before = 0.0;
	for (int second = 1; second <= 40; ++second)
	{
		Run(1.0, crate);
		const double speed = SpeedOf(crate).x;
		EXPECT_GT(speed, before - 2.0) << second;
		EXPECT_LT(speed, 100.0);
		EXPECT_NEAR(PlaceOf(crate).z, 491.0, 9.0) << second;
		before = speed;
	}
	EXPECT_GT(before, 45.0);
	EXPECT_NEAR(PlaceOf(crate).y, 0.0, 20.0);
}

TEST_F(LiquidFluids, TiltedOnesHoldThingsAtTheirSurface)
{
	const double slope = 0.06;
	Start(River(slope, 150.0));
	auto* crate = Float({300.0, 0.0, 500.0 - 300.0 * slope});
	Run(4.0, crate);
	for (int i = 0; i < 200; ++i)
	{
		Run(0.1, crate);
		const auto place = PlaceOf(crate);
		ASSERT_LT(place.x, 8000.0);
		EXPECT_NEAR(place.z, 500.0 - place.x * slope - 9.0, 12.0) << place.x;
	}
	EXPECT_GT(PlaceOf(crate).x, 1500.0);
}

TEST_F(LiquidFluids, RiversCarryPlayers)
{
	Start(River(0.1, 200.0));
	const double surface = 500.0 - 100.0;
	const auto swimming = engine::CurrentAt({1000.0, 0.0, surface - 40.0}, 3);
	EXPECT_NEAR(swimming.x, 200.0, 0.1);
	EXPECT_NEAR(swimming.z, -20.0, 0.1);
	const auto wading = engine::CurrentAt({1000.0, 0.0, surface - 5.0}, 1);
	EXPECT_GT(wading.x, 0.0);
	EXPECT_LT(wading.x, 100.0);
	// on a bridge over it, on land, and where it isn't
	EXPECT_EQ(engine::CurrentAt({1000.0, 0.0, surface + 20.0}, 1).x, 0.0);
	EXPECT_EQ(engine::CurrentAt({1000.0, 0.0, surface - 40.0}, 0).x, 0.0);
	EXPECT_EQ(engine::CurrentAt({1000.0, 900.0, surface - 40.0}, 3).x, 0.0);
}

TEST_F(LiquidFluids, ThingsGoUpAndDownWithThem)
{
	auto level = River(0.0, 100.0);
	level->liquidBodies[0].model = 3;
	level->liquidBodies[0].low = 201.0;
	level->liquidMoves = std::make_unique<liquid::Moves>(level->liquidBodies);
	Start(level);
	// a riverbed at 320
	static void* const slab = BoxCollide(4000.0f);
	const Vector3f under{4000.0f, 0.0f, 320.0f - 4000.0f}, zero{};
	ObjectParams params;
	Virtual<CreatePolyObjectFn>(server_, PhysicsSlots().createPolyObjectStatic)(server_, slab, 0, &under, &zero, &params);
	auto* crate = Float({300.0, 0.0, 492.0});
	Run(2.0, crate);
	// down as fast as a door
	for (int i = 0; i < 100; ++i)
	{
		level->liquidMoves->Set(3, -i, 100.0);
		Run(0.05, crate);
	}
	Run(2.0, crate);
	EXPECT_NEAR(PlaceOf(crate).z, 500.0 - 99.0 - 9.0, 9.0);
	// it stands still
	const double carried = SpeedOf(crate).x;
	level->liquidMoves->Set(3, -99.0, 0.0);
	Run(15.0, crate);
	EXPECT_LT(SpeedOf(crate).x, carried * 0.7);
	// gone, what was in it lies in the bed
	level->liquidMoves->Set(3, -201.0, 0.0);
	Run(3.0, crate);
	EXPECT_NEAR(PlaceOf(crate).z, 344.0, 14.0);
	Run(20.0, crate);
	EXPECT_TRUE(Virtual<bool (*)(const void*)>(crate, PhysicsSlots().isAsleep)(crate));
	// and is lifted again when it's back
	level->liquidMoves->Set(3, 0.0, 0.0);
	// what sleeps is looked at a few times a second
	std::this_thread::sleep_for(std::chrono::milliseconds(250));
	Run(20.0, crate);
	EXPECT_NEAR(PlaceOf(crate).z, 491.0, 12.0);
}

TEST_F(LiquidFluids, StillOnesLetThingsSleep)
{
	Start(River(0.0, 0.0));
	auto* crate = Float({1536.0, 0.0, 492.0});
	Run(90.0, crate);
	EXPECT_TRUE(Virtual<bool (*)(const void*)>(crate, PhysicsSlots().isAsleep)(crate));
}

/// How long a step takes with many crates afloat. Not touching: piled up, vphysics asks the game's collision solver, which isn't here
TEST_F(LiquidFluids, DISABLED_ManyAfloat)
{
	for (const double flow : {0.0, 100.0})
	{
		for (const int count : {100, 300})
		{
			Start(River(0.0, flow));
			std::vector<void*> crates;
			for (int i = 0; i < count; ++i)
				crates.push_back(Float({300.0 + i / 5 * 110.0, i % 5 * 110.0 - 220.0, 492.0}));
			Run(1.0, crates.front());
			const auto start = std::chrono::steady_clock::now();
			constexpr int Steps = 200;
			for (int i = 0; i < Steps; ++i)
				Virtual<void (*)(void*, float)>(server_, PhysicsSlots().simulate)(server_, 0.015f);
			const double each = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count() / Steps;
			std::printf("%d crates in a river of %.0f: %.0f us a step, %.2f us a crate\n", count, flow, each, each / count);
		}
	}
}
