#include "gmx/vphysics/broadphase_patch.h"
#if defined(_WIN32)
#include "vphysics/game_vphysics.h"
#endif

#include <gtest/gtest.h>

#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <random>
#include <vector>

using gmx::math::Vector3d;
using gmx::vphysics::BroadphaseCell;
using gmx::vphysics::OptimalCell;

namespace
{
	/// sub_18009DF30 as shipped, with min == max: float centre, floorf and ceilf
	BroadphaseCell StockCell(const Vector3d& center, double radius)
	{
		float c[3] = {static_cast<float>(center.x), static_cast<float>(center.y), static_cast<float>(center.z)};
		int level = static_cast<int>((std::bit_cast<std::uint64_t>(radius + radius) >> 52) & 0x7FF) - 1022;
		if (level < -40)
			level = -40;
		BroadphaseCell cell;
		int* low[3] = {&cell.x, &cell.y, &cell.z};
		for (;; ++level)
		{
			double inverse = std::ldexp(1.0, -(level - 1));
			bool fits = true;
			for (int k = 0; k < 3 && fits; ++k)
			{
				*low[k] = static_cast<int>(std::floor(static_cast<float>((c[k] - radius) * inverse)));
				fits = static_cast<int>(std::ceil(static_cast<float>((c[k] + radius) * inverse))) <= *low[k] + 2;
			}
			if (fits)
				break;
		}
		cell.rasterLevel = level - 1;
		cell.sizeLevel = level;
		return cell;
	}

	bool Contains(const BroadphaseCell& cell, const Vector3d& center, double radius)
	{
		double raster = std::ldexp(1.0, cell.rasterLevel);
		double c[3] = {center.x, center.y, center.z};
		int low[3] = {cell.x, cell.y, cell.z};
		for (int k = 0; k < 3; ++k)
		{
			if (low[k] * raster > c[k] - radius || (low[k] + 2) * raster < c[k] + radius)
				return false;
		}
		return true;
	}
}

TEST(Broadphase, PicksStocksCellNearTheOrigin)
{
	for (const auto& [center, radius] : {std::pair{Vector3d{1.25, -3.5, 7.0}, 0.6}, std::pair{Vector3d{-120.3, 40.0, 0.01}, 2.5},
			 std::pair{Vector3d{300.0, 300.0, -300.0}, 0.05}})
	{
		BroadphaseCell cell;
		EXPECT_EQ(OptimalCell(center, radius, radius, cell), radius);
		auto stock = StockCell(center, radius);
		EXPECT_EQ(cell.x, stock.x);
		EXPECT_EQ(cell.y, stock.y);
		EXPECT_EQ(cell.z, stock.z);
		EXPECT_EQ(cell.rasterLevel, stock.rasterLevel);
		EXPECT_EQ(cell.sizeLevel, stock.sizeLevel);
	}
}

TEST(Broadphase, FarCellsHoldTheirSphere)
{
	// 2^32 + 777 in: floats are 8 m apart here
	Vector3d center{109092189.0538, -2.31, 0.4};
	BroadphaseCell cell;
	OptimalCell(center, 0.75, 0.75, cell);
	EXPECT_TRUE(Contains(cell, center, 0.75));
}

TEST(Broadphase, CellsStayInsideInt)
{
	// 2^40 in, past where a small sphere's grid coordinate fits in an int
	Vector3d center{2.0 * 1.4e10, 1.4e10, -1.4e10};
	BroadphaseCell cell;
	OptimalCell(center, 0.1, 0.1, cell);
	EXPECT_TRUE(Contains(cell, center, 0.1));
	EXPECT_LT(std::abs(static_cast<double>(cell.x)), 1073741825.0);
}

TEST(Broadphase, SurelyOverlapIsNeverWrong)
{
	// the whole test, in double, against the quick one
	std::mt19937_64 random(3);
	std::uniform_real_distribution<double> unit(-1.0, 1.0);
	int apart = 0, touching = 0, unsure = 0;
	for (int i = 0; i < 3000000; ++i)
	{
		const double span = std::ldexp(1.0, static_cast<int>(random() % 34)), reach = std::ldexp(std::abs(unit(random)), static_cast<int>(random() % 12) - 3);
		const Vector3d center{unit(random) * span, unit(random) * span, unit(random) * span};
		Vector3d way{unit(random), unit(random), unit(random)};
		way = way * (reach / std::sqrt(gmx::math::LengthSqr(way)));
		// mostly right at the edge, where a bit decides
		const double by = i % 3 == 0 ? unit(random) * 4.0 : 1.0 + unit(random) * std::ldexp(1.0, -static_cast<int>(random() % 50));
		const Vector3d other = center + way * by;
		const gmx::math::Vector3f rounded{static_cast<float>(other.x), static_cast<float>(other.y), static_cast<float>(other.z)};
		const auto sure = gmx::vphysics::SurelyOverlap(center, rounded, reach);
		if (!sure)
		{
			++unsure;
			continue;
		}
		ASSERT_EQ(*sure, gmx::math::LengthSqr(other - center) <= reach * reach) << center.x << " " << other.x << " " << reach;
		// one near the origin has only its float
		ASSERT_EQ(*sure, gmx::math::LengthSqr(Vector3d(rounded) - center) <= reach * reach);
		*sure ? ++touching : ++apart;
	}
	EXPECT_GT(apart, 300000);
	EXPECT_GT(touching, 300000);
	EXPECT_GT(unsure, 1000);
}

TEST(Broadphase, SurelyOverlapLeavesBrokenCentresAlone)
{
	const float nan = std::numeric_limits<float>::quiet_NaN(), infinity = std::numeric_limits<float>::infinity();
	EXPECT_FALSE(gmx::vphysics::SurelyOverlap({1.0, 2.0, 3.0}, {nan, 2.0f, 3.0f}, 1.0));
	EXPECT_FALSE(gmx::vphysics::SurelyOverlap({1.0, 2.0, 3.0}, {infinity, 2.0f, 3.0f}, 1.0));
	EXPECT_FALSE(gmx::vphysics::SurelyOverlap({1.0, 2.0, 3.0}, {1.0f, 2.0f, 3.0f}, std::numeric_limits<double>::quiet_NaN()));
	EXPECT_EQ(gmx::vphysics::SurelyOverlap({1.0, 2.0, 3.0}, {10.0f, 2.0f, 3.0f}, 1.0), false);
	EXPECT_EQ(gmx::vphysics::SurelyOverlap({1.0, 2.0, 3.0}, {1.5f, 2.0f, 3.0f}, 1.0), true);
}

#if defined(_WIN32)
namespace
{
	using namespace gmx::vphysics;

	/// Boxes falling, boxes held still and pulled through them, asleep, and let go again. Everything about them after each step
	std::vector<std::uint32_t> PlayBoxes(unsigned seed)
	{
		constexpr int SetGravitySlot = 3, CreatePolyObjectSlot = 7, EnableCollisionsSlot = 12, EnableMotionSlot = 15, WakeSlot = 24, SleepSlot = 25,
					  SetPositionSlot = 45, GetPositionSlot = 47, SetVelocitySlot = 49, GetVelocitySlot = 51;
		if (auto* number = test::RandomSeed())
			*number = 1;
		std::mt19937 random(seed);
		auto unit = [&] { return std::uniform_real_distribution<float>(-1.0f, 1.0f)(random); };
		static void* const small = test::BoxCollide(8.0f);
		static void* const big = test::BoxCollide(300.0f);
		auto* environment = test::CreateEnvironment();
		const Vector3f gravity{0.0f, 0.0f, -600.0f}, below{0.0f, 0.0f, -300.0f}, zero{};
		Virtual<void (*)(void*, const Vector3f&)>(environment, SetGravitySlot)(environment, gravity);
		ObjectParams params;
		Virtual<CreatePolyObjectFn>(environment, PhysicsSlots().createPolyObjectStatic)(environment, big, 0, &below, &zero, &params);
		std::vector<void*> boxes;
		for (int i = 0; i < 60; ++i)
		{
			params.mass = 50.0f;
			params.volume = 4096.0f;
			const Vector3f place{120.0f * unit(), 120.0f * unit(), 60.0f + 100.0f * (1.0f + unit())}, angles{90.0f * unit(), 90.0f * unit(), 0.0f};
			boxes.push_back(Virtual<CreatePolyObjectFn>(environment, CreatePolyObjectSlot)(environment, small, 0, &place, &angles, &params));
			if (i % 3 == 0)
				Virtual<void (*)(void*, bool)>(boxes.back(), EnableMotionSlot)(boxes.back(), false);
			if (i % 5 != 4)
				Virtual<void (*)(void*)>(boxes.back(), WakeSlot)(boxes.back());
		}
		std::vector<std::uint32_t> seen;
		for (int step = 0; step < 200; ++step)
		{
			for (std::size_t i = 0; i < boxes.size(); i += 3)
			{
				// held ones, where they're told
				const Vector3f place{120.0f * unit(), 120.0f * unit(), 20.0f + 60.0f * (1.0f + unit())}, angles{90.0f * unit(), 0.0f, 0.0f};
				if (step % 4 == 0)
					Virtual<void (*)(void*, const Vector3f&, const Vector3f&, bool)>(boxes[i], SetPositionSlot)(boxes[i], place, angles, true);
			}
			auto* one = boxes[random() % boxes.size()];
			switch (random() % 6)
			{
			case 0:
				Virtual<void (*)(void*)>(one, SleepSlot)(one);
				break;
			case 1:
				Virtual<void (*)(void*)>(one, WakeSlot)(one);
				break;
			case 2:
				Virtual<void (*)(void*, bool)>(one, EnableMotionSlot)(one, step % 2 == 0);
				break;
			case 3:
				Virtual<void (*)(void*, bool)>(one, EnableCollisionsSlot)(one, step % 3 != 0);
				break;
			case 4:
			{
				const Vector3f velocity{300.0f * unit(), 300.0f * unit(), 300.0f * unit()};
				Virtual<void (*)(void*, const Vector3f*, const Vector3f*)>(one, SetVelocitySlot)(one, &velocity, nullptr);
				break;
			}
			default:
				break;
			}
			Virtual<void (*)(void*, float)>(environment, PhysicsSlots().simulate)(environment, 0.015f);
			for (auto* box : boxes)
			{
				Vector3f now[4]{};
				Virtual<void (*)(void*, Vector3f*, Vector3f*)>(box, GetPositionSlot)(box, &now[0], &now[1]);
				Virtual<void (*)(void*, Vector3f*, Vector3f*)>(box, GetVelocitySlot)(box, &now[2], &now[3]);
				for (const auto& vector : now)
					for (float value : {vector.x, vector.y, vector.z})
						seen.push_back(std::bit_cast<std::uint32_t>(value));
			}
		}
		test::DestroyEnvironment(environment);
		return seen;
	}
}

TEST(Broadphase, SkippedPairsDontMatterToTheDll)
{
	if (!test::LoadGameVphysics())
		GTEST_SKIP() << "no vphysics.dll";
	constexpr unsigned Scenes = 12;
	std::vector<std::vector<std::uint32_t>> stock;
	for (unsigned seed = 0; seed < Scenes; ++seed)
		stock.push_back(PlayBoxes(seed));
	ASSERT_EQ(stock[0], PlayBoxes(0)) << "the DLL's own again";
	auto applied = BroadphasePatch().Apply(gmx::platform::windows::ImageFromBase(GetModuleHandleW(L"vphysics.dll"), "vphysics.dll"));
	ASSERT_TRUE(applied) << applied.error();
	for (unsigned seed = 0; seed < Scenes; ++seed)
		EXPECT_TRUE(PlayBoxes(seed) == stock[seed]) << "scene " << seed;
	BroadphasePatch::Remove();
}
#endif
