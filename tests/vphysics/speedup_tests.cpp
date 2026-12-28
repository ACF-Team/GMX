#include "gmx/vphysics/contact_solver_math.h"
#include "gmx/vphysics/contact_solver_patch.h"
#include "gmx/vphysics/event_list_index.h"
#include "gmx/vphysics/event_list_patch.h"
#if defined(_WIN32)
#include "vphysics/game_vphysics.h"
#else
#include "gmx/hooking/detour.h"
#include "gmx/platform/module.h"

#include <dlfcn.h>
#include <filesystem>
#endif

#include <gtest/gtest.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <random>

using namespace gmx;
using namespace gmx::vphysics;

// The physics speedups against the game's own vphysics.dll, to the bit

namespace
{
#if defined(_WIN32)
	bool LoadPhysics()
	{
		return test::LoadGameVphysics();
	}
	ModuleImage Image()
	{
		return platform::windows::ImageFromBase(GetModuleHandleW(L"vphysics.dll"), "vphysics.dll");
	}
#else
	/// The server's vphysics_srv.so, which wants the two beside it first
	bool LoadPhysics()
	{
		static const bool loaded = [] {
			const std::filesystem::path bin = GMX_GAME_BIN_DIR;
			if (!std::filesystem::exists(bin / "vphysics_srv.so"))
				return false;
			Detour::FollowSwitch(true);
			dlopen((bin / "libtier0_srv.so").c_str(), RTLD_NOW | RTLD_GLOBAL);
			dlopen((bin / "libvstdlib_srv.so").c_str(), RTLD_NOW | RTLD_GLOBAL);
			return dlopen((bin / "vphysics_srv.so").c_str(), RTLD_NOW) != nullptr;
		}();
		return loaded;
	}
	ModuleImage Image()
	{
		return *platform::FindLoadedModule("vphysics.dll");
	}
#endif

	/// The same bits, or both NaN
	bool Same(double a, double b)
	{
		return std::bit_cast<std::uint64_t>(a) == std::bit_cast<std::uint64_t>(b) || (std::isnan(a) && std::isnan(b));
	}

	template <class T>
	T& At(void* base, std::size_t offset)
	{
		return *reinterpret_cast<T*>(static_cast<std::byte*>(base) + offset);
	}

	/// Contact matrices, and worse
	struct Numbers
	{
		std::mt19937_64 random;
		int kind = 0;

		double One()
		{
			std::uniform_real_distribution<double> unit(-1.0, 1.0);
			switch (kind)
			{
			case 1: // mostly zeros, of both signs
				return random() % 8 ? (random() % 2 ? 0.0 : -0.0) : unit(random);
			case 2: // far apart
				return std::ldexp(unit(random), static_cast<int>(random() % 600) - 300);
			case 3: // over the edge now and then
				if (random() % 200 == 0)
					return random() % 2 ? std::numeric_limits<double>::infinity() : std::numeric_limits<double>::quiet_NaN();
				return random() % 6 ? 0.0 : unit(random);
			case 4: // too small for a normal double
				return random() % 3 ? unit(random) * 1e-160 : unit(random) * 1e-310;
			default:
				return unit(random);
			}
		}
		std::vector<double> Many(std::size_t count)
		{
			std::vector<double> many(count);
			for (auto& value : many)
				value = One();
			return many;
		}
	};

	void ExpectSame(const std::vector<double>& stock, const std::vector<double>& ours, const char* what, int size, int kind)
	{
		ASSERT_EQ(stock.size(), ours.size());
		for (std::size_t i = 0; i < stock.size(); ++i)
			ASSERT_TRUE(Same(stock[i], ours[i])) << what << " at " << i << ", size " << size << ", kind " << kind << ": " << stock[i] << " and " << ours[i];
	}

	int SizeOf(int round)
	{
		return round < 70 ? round : round % 9 == 0 ? 300 + round % 13 : 70 + round % 90;
	}
}

TEST(PhysicsSpeedups, FindsTheirFunctions)
{
	if (!LoadPhysics())
		GTEST_SKIP() << "no vphysics";
	auto image = Image();
	auto solver = ContactSolverSites::Locate(image);
	ASSERT_TRUE(solver) << solver.error();
#if defined(_WIN32)
	EXPECT_EQ(solver->solve - image.base, 0xA5E60u);
	EXPECT_EQ(solver->addRow - image.base, 0xA5150u);
#else
	EXPECT_EQ(solver->solve - image.base, 0xEB070u);
#endif
	auto lists = EventListSites::Locate(image);
	ASSERT_TRUE(lists) << lists.error();
#if defined(_WIN32)
	EXPECT_EQ(lists->add - image.base, 0xAAED0u);
#else
	EXPECT_EQ(lists->add - image.base, 0x10FF60u);
#endif
}

TEST(PhysicsSpeedups, AddUpLikeTheDll)
{
	if (!LoadPhysics())
		GTEST_SKIP() << "no vphysics";
	auto sites = ContactSolverSites::Locate(Image());
	ASSERT_TRUE(sites) << sites.error();
	namespace math = contact_solver;
	int sparse = 0;
	for (int round = 0; round < 1500; ++round)
	{
		const int kind = round % 5, size = SizeOf(round / 5);
		Numbers numbers{std::mt19937_64(static_cast<std::uint64_t>(round)), kind};
		const int stride = size + (round % 3 == 0 ? 0 : round % 5);
		const auto cells = static_cast<std::size_t>(std::max(1, size * stride + stride));
		const auto length = static_cast<std::size_t>(size) + 1;
		auto matrix = numbers.Many(cells);
		auto x = numbers.Many(length);
		auto other = numbers.Many(length);

#if defined(_WIN32)
		{
			auto stock = other, ours = other;
			double factor = numbers.One();
			reinterpret_cast<void (*)(double*, const double*, double, int, int)>(sites->addRow)(stock.data(), x.data(), factor, size, round % 2);
			math::AddMultipleRow(ours.data(), x.data(), factor, size);
			ExpectSame(stock, ours, "AddMultipleRow", size, kind);
		}
#endif
		{
			alignas(16) std::byte lu[0x80]{};
			auto stock = other, ours = other;
			At<double*>(lu, 0x08) = matrix.data();
			At<double*>(lu, 0x38) = stock.data();
			At<double*>(lu, 0x40) = x.data();
			At<int>(lu, 0x48) = stride;
			At<int>(lu, 0x4C) = size;
			reinterpret_cast<void (*)(void*)>(sites->multiplyLower)(lu);
			math::MultiplyFromLast(matrix.data(), stride, size, size, x.data(), ours.data());
			ExpectSame(stock, ours, "MultiplyFromLast", size, kind);
		}
		{
			alignas(16) std::byte lu[0x80]{};
			auto stock = other, ours = other, stockX = x, ourX = x;
			At<double*>(lu, 0x10) = matrix.data();
			At<double*>(lu, 0x30) = stock.data();
			At<double*>(lu, 0x38) = stockX.data();
			At<int>(lu, 0x48) = stride;
			At<int>(lu, 0x4C) = size;
			reinterpret_cast<void (*)(void*)>(sites->solveUpper)(lu);
			math::SolveUpper(matrix.data(), stride, size, ourX.data(), ours.data());
			ExpectSame(stock, ours, "SolveUpper", size, kind);
			ExpectSame(stockX, ourX, "SolveUpper's x", size, kind);
		}
		math::SparseMatrix zeroless;
		const bool built = zeroless.Build(matrix.data(), stride, size);
		sparse += built;
		{
			alignas(16) std::byte great[0x28]{};
			auto stock = other, ours = other, ourSparse = other;
			At<int>(great, 0x08) = size;
			At<int>(great, 0x0C) = stride;
			At<double*>(great, 0x10) = matrix.data();
			At<double*>(great, 0x18) = x.data();
			At<double*>(great, 0x20) = stock.data();
			reinterpret_cast<void (*)(void*)>(sites->multiply)(great);
			math::MultiplyInTurns(matrix.data(), stride, size, x.data(), ours.data());
			ExpectSame(stock, ours, "MultiplyInTurns", size, kind);
			if (built && zeroless.MultiplyInTurns(x.data(), ourSparse.data()))
				ExpectSame(stock, ourSparse, "sparse MultiplyInTurns", size, kind);
		}
		if (size > 0)
		{
			std::vector<int> order(static_cast<std::size_t>(size));
			for (int i = 0; i < size; ++i)
				order[static_cast<std::size_t>(i)] = i;
			std::ranges::shuffle(order, numbers.random);
			const int actives = static_cast<int>(numbers.random() % static_cast<std::uint64_t>(size + 1));
			const int current = static_cast<int>(numbers.random() % static_cast<std::uint64_t>(size));
			alignas(16) std::byte solver[0x200]{};
			auto stock = other, ours = other, ourSparse = other;
			At<double*>(solver, 0x40) = x.data();
			At<double*>(solver, 0x50) = stock.data();
			At<int*>(solver, 0x68) = order.data();
			At<int>(solver, 0x78) = size;
			At<int>(solver, 0x7C) = stride;
			At<int>(solver, 0x80) = actives;
			At<int>(solver, 0x88) = current;
			At<double*>(solver, 0x130) = matrix.data();
			reinterpret_cast<void (*)(void*)>(sites->multiplyActive)(solver);
			auto rest = [&](std::vector<double>& out) {
				for (int i = actives; i < size; ++i)
				{
					auto row = static_cast<std::size_t>(order[static_cast<std::size_t>(i)]);
					out[row] = out[row] + matrix[row * static_cast<std::size_t>(stride) + static_cast<std::size_t>(order[static_cast<std::size_t>(current)])];
				}
			};
			math::MultiplyPicked(matrix.data(), stride, order.data() + actives, size - actives, order.data(), actives, x.data(), ours.data());
			rest(ours);
			ExpectSame(stock, ours, "MultiplyPicked", size, kind);
			if (built && zeroless.MultiplyPicked(order.data() + actives, size - actives, order.data(), actives, x.data(), ourSparse.data()))
			{
				rest(ourSparse);
				ExpectSame(stock, ourSparse, "sparse MultiplyPicked", size, kind);
			}
			// numerical_stability_ok leaves its sums behind
			auto stockSums = other, ourSums = other;
			auto desired = numbers.Many(length);
			At<double>(solver, 0x10) = 1e-4;
			At<double*>(solver, 0x20) = matrix.data();
			At<double*>(solver, 0x28) = desired.data();
			At<double*>(solver, 0x30) = stockSums.data();
			At<double*>(solver, 0x38) = x.data();
			At<double*>(solver, 0x48) = other.data();
			reinterpret_cast<int (*)(void*)>(sites->stable)(solver);
			if (built && zeroless.MultiplyFromLast(x.data(), ourSums.data()))
			{
				for (std::size_t i = 0; i + 1 < length; ++i)
					ourSums[i] = ourSums[i] - desired[i];
				ExpectSame(stockSums, ourSums, "sparse MultiplyFromLast", size, kind);
			}
		}
		if (HasFatalFailure())
			return;
	}
	EXPECT_GT(sparse, 200);
}

namespace
{
	/// Whole systems as the friction solver hands them over, solved from start to end
	std::vector<double> SolveSystems(std::uintptr_t solve, std::vector<int>& answers)
	{
		std::vector<double> all;
		answers.clear();
		for (int round = 0; round < 250; ++round)
		{
			std::mt19937_64 random(static_cast<std::uint64_t>(round) + 77);
			std::uniform_real_distribution<double> unit(-1.0, 1.0);
			const int size = round < 40 ? round + 2 : 20 + static_cast<int>(random() % 160);
			const int bodies = std::max(1, size / 4);
			const auto n = static_cast<std::size_t>(size);
			// contacts between bodies: J * M^-1 * J^T
			std::vector<std::array<int, 2>> between(n);
			std::vector<std::array<std::array<double, 6>, 2>> arms(n);
			for (std::size_t i = 0; i < n; ++i)
			{
				between[i] = {static_cast<int>(random() % static_cast<std::uint64_t>(bodies)), static_cast<int>(random() % static_cast<std::uint64_t>(bodies + 1)) - 1};
				if (between[i][1] == between[i][0])
					between[i][1] = -1;
				for (int side = 0; side < 2; ++side)
					for (int k = 0; k < 6; ++k)
						arms[i][static_cast<std::size_t>(side)][static_cast<std::size_t>(k)] = (k == 1 ? 1.0 : unit(random) * 0.6) * (side ? -1.0 : 1.0);
			}
			std::vector<double> matrix(n * n + 4), desired(n + 4), x(n + 4);
			for (std::size_t i = 0; i < n; ++i)
			{
				desired[i] = unit(random);
				for (std::size_t j = 0; j < n; ++j)
				{
					double sum = 0.0;
					for (std::size_t a = 0; a < 2; ++a)
						for (std::size_t b = 0; b < 2; ++b)
							if (between[i][a] >= 0 && between[i][a] == between[j][b])
								for (std::size_t k = 0; k < 6; ++k)
									sum += arms[i][a][k] * arms[j][b][k];
					matrix[i * n + j] = sum;
				}
			}
			// IVP_U_Memory: its first block, the current one, where it is and its end
			std::vector<std::byte> block(n * (n * 40 + 256) + 65536);
			alignas(16) std::byte memory[0x40]{};
			auto start = (reinterpret_cast<std::uintptr_t>(block.data()) + 63) & ~std::uintptr_t{31};
			At<void*>(memory, 0x00) = block.data();
			At<void*>(memory, 0x08) = block.data();
			At<std::uintptr_t>(memory, 0x10) = start;
			At<std::uintptr_t>(memory, 0x18) = reinterpret_cast<std::uintptr_t>(block.data() + block.size() - 64);
			alignas(16) std::byte solver[0x240]{};
			using SolveFn = int (*)(void*, double*, double*, double*, int, int, void*);
			answers.push_back(reinterpret_cast<SolveFn>(solve)(solver, matrix.data(), desired.data(), x.data(), size,
				static_cast<int>(random() % n), memory));
			all.insert(all.end(), x.begin(), x.begin() + size);
		}
		return all;
	}
}

TEST(PhysicsSpeedups, SolveContactsLikeTheDll)
{
	if (!LoadPhysics())
		GTEST_SKIP() << "no vphysics";
	auto sites = ContactSolverSites::Locate(Image());
	ASSERT_TRUE(sites) << sites.error();
	std::vector<int> stockAnswers, ourAnswers;
	auto stock = SolveSystems(sites->solve, stockAnswers);
	ExpectSame(stock, SolveSystems(sites->solve, ourAnswers), "the DLL's own again", 0, 0);
	if (HasFatalFailure())
		return;
	auto applied = ContactSolverPatch().Apply(Image());
	ASSERT_TRUE(applied) << applied.error();
	auto ours = SolveSystems(sites->solve, ourAnswers);
	ContactSolverPatch::Remove();
	EXPECT_EQ(stockAnswers, ourAnswers);
	EXPECT_GT(std::ranges::count(stockAnswers, 1), 100);
	ExpectSame(stock, ours, "init_and_solve_lc", 0, 0);
}

namespace
{
	/// Turns of a list, with everything about it but its shortcuts after each
	std::vector<std::uint64_t> PlayList(const EventListSites& sites, unsigned seed, int turns)
	{
		std::vector<std::uint64_t> seen;
		alignas(16) std::byte list[32]{};
		reinterpret_cast<void* (*)(void*, int)>(sites.construct)(list, 8);
		std::mt19937 random(seed);
		std::uniform_real_distribution<float> unit(0.0f, 100.0f);
		std::vector<std::uint32_t> live;
		const float nan = std::numeric_limits<float>::quiet_NaN();
		auto entry = [&](std::uint32_t at) { return At<std::byte*>(list, 8) + std::size_t{at} * 24; };
		for (int turn = 0; turn < turns; ++turn)
		{
			const int wanted = turn % 6000 < 3000 ? 7 : 3;
			const auto roll = random() % 1000;
			if (live.empty() || static_cast<int>(random() % 10) < wanted)
			{
				float value = seed % 3 == 0 ? std::floor(unit(random)) : unit(random);
				if (seed % 5 == 4 && roll == 0)
					value = nan;
				// into an empty list it crashes the DLL
				if (seed % 7 == 6 && roll < 20 && !live.empty())
					value = std::numeric_limits<float>::infinity();
				live.push_back(reinterpret_cast<std::uint32_t (*)(void*, void*, float)>(sites.add)(list, reinterpret_cast<void*>(static_cast<std::uintptr_t>(turn) + 1), value));
				seen.push_back(live.back());
			}
			else
			{
				std::size_t which = roll < 500 ? random() % live.size() : 0;
				std::uint32_t at = live[which];
				if (roll >= 500)
				{
					at = At<std::uint32_t>(list, 24);
					which = static_cast<std::size_t>(std::ranges::find(live, at) - live.begin());
				}
				live.erase(live.begin() + static_cast<std::ptrdiff_t>(which));
				reinterpret_cast<void (*)(void*, std::uint32_t)>(sites.remove)(list, at);
			}
			if (roll == 7)
			{
				// what the hull manager does every 10 s
				const float by = unit(random);
				for (std::uint32_t at = At<std::uint32_t>(list, 24); at != 0xFFFF; at = At<std::uint16_t>(entry(at), 4))
					At<float>(entry(at), 8) -= by;
				At<float>(list, 16) -= by;
			}
			seen.push_back(std::uint64_t{At<std::uint32_t>(list, 16)} << 32 | At<std::uint32_t>(list, 24));
			seen.push_back(std::uint64_t{At<std::uint32_t>(list, 28)} << 32 | At<std::uint32_t>(list, 0));
			if (turn % 97 == 0)
			{
				std::uint32_t before = 0xFFFF;
				std::size_t length = 0;
				for (std::uint32_t at = At<std::uint32_t>(list, 24); at != 0xFFFF; before = at, at = At<std::uint16_t>(entry(at), 4))
				{
					seen.push_back(std::uint64_t{at} << 32 | At<std::uint32_t>(entry(at), 8));
					seen.push_back(At<std::uint64_t>(entry(at), 16));
					EXPECT_EQ(At<std::uint16_t>(entry(at), 6), before);
					++length;
				}
				EXPECT_EQ(length, live.size());
			}
		}
		// some go with entries left, and the next list is in the same place
		while (seed % 2 == 0 && !live.empty())
		{
			reinterpret_cast<void (*)(void*, std::uint32_t)>(sites.remove)(list, live.back());
			live.pop_back();
		}
		return seen;
	}
}

TEST(PhysicsSpeedups, KeepListsLikeTheDll)
{
	if (!LoadPhysics())
		GTEST_SKIP() << "no vphysics";
	auto sites = EventListSites::Locate(Image());
	ASSERT_TRUE(sites) << sites.error();
	std::vector<std::vector<std::uint64_t>> stock;
	constexpr int Lists = 30, Turns = 14000;
	for (unsigned seed = 0; seed < Lists; ++seed)
		stock.push_back(PlayList(*sites, seed, Turns));
	auto applied = EventListPatch().Apply(Image());
	ASSERT_TRUE(applied) << applied.error();
	for (unsigned seed = 0; seed < Lists; ++seed)
	{
		// with a NaN in it, where the DLL puts the next one depends on its shortcuts. Those lists only have to stay whole
		auto ours = PlayList(*sites, seed, Turns);
		if (seed % 5 != 4)
			EXPECT_TRUE(ours == stock[seed]) << "list " << seed;
	}
	EventListPatch::Remove();
}

TEST(PhysicsSpeedups, IndexKeepsTheOrder)
{
	EventListIndex index;
	std::vector<std::uint16_t> order;
	std::mt19937 random(5);
	for (int turn = 0; turn < 60000; ++turn)
	{
		if (order.empty() || (order.size() < 5000 && random() % 5 < 3))
		{
			std::uint16_t entry = 0;
			do
				entry = static_cast<std::uint16_t>(random() % 20000);
			while (std::ranges::find(order, entry) != order.end());
			auto at = random() % (order.size() + 1);
			ASSERT_TRUE(index.Insert(entry, at < order.size() ? order[at] : EventListIndex::None));
			order.insert(order.begin() + static_cast<std::ptrdiff_t>(at), entry);
			EXPECT_EQ(index.Before(entry), at ? order[at - 1] : EventListIndex::None);
		}
		else
		{
			auto at = random() % order.size();
			ASSERT_TRUE(index.Remove(order[at]));
			EXPECT_FALSE(index.Remove(order[at]));
			order.erase(order.begin() + static_cast<std::ptrdiff_t>(at));
		}
		ASSERT_EQ(index.Size(), static_cast<int>(order.size()));
	}
	for (std::size_t at = 1; at < order.size(); ++at)
		ASSERT_EQ(index.Before(order[at]), order[at - 1]);
}
