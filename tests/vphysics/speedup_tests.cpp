#if !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS
#endif
#include "gmx/vphysics/collide_bounds_patch.h"
#include "gmx/vphysics/contact_solver_math.h"
#include "gmx/vphysics/contact_solver_patch.h"
#include "gmx/vphysics/event_list_index.h"
#include "gmx/vphysics/event_list_patch.h"
#include "gmx/vphysics/hit_solver_patch.h"
#include "gmx/vphysics/step_memory_patch.h"
#include "gmx/vphysics/weld_patch.h"
#if defined(_WIN32)
#include "vphysics/game_vphysics.h"
#else
#include "gmx/hooking/detour.h"
#include "gmx/platform/module.h"
#include "gmx/vphysics/static_objects.h"
#include "gmx/vphysics/vphysics_patch.h"

#include <dlfcn.h>
#endif

#include <gtest/gtest.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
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
	auto welds = WeldSites::Locate(image);
	ASSERT_TRUE(welds) << welds.error();
#if defined(_WIN32)
	auto memory = StepMemorySites::Locate(image);
	ASSERT_TRUE(memory) << memory.error();
	EXPECT_EQ(memory->newBlock - image.base, 0x72AE0u);
	EXPECT_EQ(welds->step - image.base, 0x33340u);
#else
	EXPECT_EQ(welds->step - image.base, 0x770C0u);
#endif
	auto lists = EventListSites::Locate(image);
	ASSERT_TRUE(lists) << lists.error();
#if defined(_WIN32)
	EXPECT_EQ(lists->add - image.base, 0xAAED0u);
	auto hits = HitSolverSites::Locate(image);
	ASSERT_TRUE(hits) << hits.error();
	EXPECT_EQ(hits->solve - image.base, 0xB6590u);
	EXPECT_EQ(hits->sine - image.base, 0xC8020u);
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

#if defined(_WIN32)
namespace
{
	/// Groups of touching objects, one after another: where each of their blocks starts and ends, by its own start
	std::vector<std::uint64_t> PlayStepMemory(const StepMemorySites& sites, unsigned seed)
	{
		using NewBlockFn = std::byte* (*)(void*, std::uint32_t);
		using GiveBackFn = void (*)(void*);
		const auto newBlock = reinterpret_cast<NewBlockFn>(sites.newBlock);
		const auto giveBack = reinterpret_cast<GiveBackFn>(sites.giveBack);
		std::vector<std::uint64_t> seen;
		std::mt19937 random(seed);
		alignas(16) std::byte memories[2][0x28]{};
		for (auto& memory : memories)
		{
			newBlock(memory, 0);
			At<void*>(memory, 0) = At<void*>(memory, 8);
		}
		for (int group = 0; group < 400; ++group)
		{
			auto& memory = memories[random() % 2];
			auto* first = At<std::byte*>(memory, 0);
			struct Block
			{
				std::byte* begin;
				std::size_t size;
				std::byte with;
			};
			std::vector<Block> blocks;
			const int count = static_cast<int>(random() % 12);
			for (int i = 0; i < count; ++i)
			{
				std::uint32_t size = random() % 4 == 0 ? random() % 40000 : 32000 + random() % (1u << (8 + random() % 14));
				if (random() % 9 == 0)
					size = 0x7FC0 + random() % 0x40;
				auto* before = At<std::byte*>(memory, 8);
				auto* data = newBlock(memory, size);
				auto* block = At<std::byte*>(memory, 8);
				EXPECT_EQ(At<std::byte*>(block, 0), before);
				EXPECT_EQ(reinterpret_cast<std::uintptr_t>(data) % 32, 0u);
				EXPECT_GE(data, block + 8);
				seen.push_back(static_cast<std::uint64_t>(At<std::byte*>(memory, 0x10) - data));
				seen.push_back(static_cast<std::uint64_t>(At<std::byte*>(memory, 0x18) - data));
				blocks.push_back({data, static_cast<std::size_t>(seen.back()), static_cast<std::byte>(random())});
				std::memset(data, static_cast<int>(blocks.back().with), blocks.back().size);
			}
			// nobody else's
			for (const auto& block : blocks)
				EXPECT_TRUE(std::all_of(block.begin, block.begin + block.size, [&](std::byte value) { return value == block.with; }));
			giveBack(memory);
			EXPECT_EQ(At<std::byte*>(memory, 8), first);
			seen.push_back(static_cast<std::uint64_t>(At<std::byte*>(memory, 0x18) - At<std::byte*>(memory, 0x10)));
			seen.push_back(static_cast<std::uint64_t>(At<std::byte*>(memory, 0x10) - first) <= 32);
		}
		// their first blocks go too
		for (auto& memory : memories)
		{
			At<void*>(memory, 0) = nullptr;
			giveBack(memory);
		}
		return seen;
	}
}

TEST(PhysicsSpeedups, KeepStepMemoryLikeTheDll)
{
	if (!LoadPhysics())
		GTEST_SKIP() << "no vphysics";
	auto sites = StepMemorySites::Locate(Image());
	ASSERT_TRUE(sites) << sites.error();
	std::vector<std::vector<std::uint64_t>> stock;
	for (unsigned seed = 0; seed < 6; ++seed)
		stock.push_back(PlayStepMemory(*sites, seed));
	auto applied = StepMemoryPatch().Apply(Image());
	ASSERT_TRUE(applied) << applied.error();
	for (unsigned seed = 0; seed < 6; ++seed)
		EXPECT_TRUE(PlayStepMemory(*sites, seed) == stock[seed]) << "seed " << seed;
	const auto counts = StepMemoryPatch::Counts();
	EXPECT_GT(counts.kept, counts.made * 5);
	EXPECT_GT(counts.waiting, 0u);
	// no more than a few of every size
	EXPECT_LT(counts.waiting, 100u);
	StepMemoryPatch::DropAfter(1000.0);
	EXPECT_EQ(StepMemoryPatch::Counts().waiting, counts.waiting);
	StepMemoryPatch::DropAfter(0.0);
	EXPECT_EQ(StepMemoryPatch::Counts().waiting, 0u);
	EXPECT_TRUE(PlayStepMemory(*sites, 0) == stock[0]);
	StepMemoryPatch::Remove();
}
#endif

namespace
{
	/// Numbers as Numbers', in float
	float OneFloat(Numbers& numbers)
	{
		if (numbers.kind == 2)
			return static_cast<float>(std::ldexp(std::uniform_real_distribution<double>(-1.0, 1.0)(numbers.random), static_cast<int>(numbers.random() % 60) - 30));
		if (numbers.kind == 4)
			return static_cast<float>(numbers.One() * 1e130);
		return static_cast<float>(numbers.One());
	}

	/// Welds between made up objects, through every function of theirs. The bits of all they change
	std::vector<std::uint32_t> PlayWelds(const WeldSites& sites, int rounds)
	{
		constexpr int WorkFloats = 0x460 / 4, CoreFloats = 0x1F0 / 4;
		std::vector<std::uint32_t> seen;
		auto see = [&](const float* values, std::size_t count) {
			for (std::size_t i = 0; i < count; ++i)
				seen.push_back(std::isnan(values[i]) ? 0x7FC00000u : std::bit_cast<std::uint32_t>(values[i]));
		};
		for (int round = 0; round < rounds; ++round)
		{
			Numbers numbers{std::mt19937_64(static_cast<std::uint64_t>(round) + 5), round % 5};
			auto fill = [&](auto& values) {
				for (auto& value : values)
					value = OneFloat(numbers);
			};
			alignas(32) std::array<std::array<float, CoreFloats>, 2> cores;
			std::array<std::array<std::byte, 0x100>, 2> objects{};
			std::array<std::byte, 0x80> constraint{};
			for (std::size_t i = 0; i < 2; ++i)
			{
				fill(cores[i]);
				// can't be moved, two ways
				const auto roll = numbers.random() % 16;
				At<std::uint32_t>(cores[i].data(), 0) = roll == 0 ? 0x2u : roll == 1 ? 0x10u : 0x8u;
				At<void*>(objects[i].data(), 0xE8) = cores[i].data();
				At<void*>(constraint.data(), 8 + i * 8) = objects[i].data();
			}
			At<float>(constraint.data(), 0x70) = OneFloat(numbers);

			// 12 floats a row, and which one it is
			std::array<std::array<float, 72>, 2> rows;
			std::array<std::array<float, 24>, 2> turned;
			alignas(32) std::array<float, WorkFloats> work;
			alignas(32) std::array<float, 8 + 64> matrix;
			fill(work);
			fill(matrix);
			// not all of them are welds
			const int count = round % 11 == 10 ? 1 + static_cast<int>(numbers.random() % 6) : 6;
			std::array<int, 6> which{0, 1, 2, 3, 4, 5};
			if (round % 13 == 12)
				std::ranges::shuffle(which, numbers.random);
			for (std::size_t i = 0; i < 2; ++i)
			{
				fill(rows[i]);
				fill(turned[i]);
				for (std::size_t row = 0; row < 6; ++row)
					At<int>(rows[i].data(), row * 48 + 32) = which[row];
				auto* input = reinterpret_cast<std::byte*>(work.data()) + 0x430 + i * 0x18;
				At<int>(input, 0) = count;
				At<void*>(input, 8) = rows[i].data();
				At<void*>(input, 16) = turned[i].data();
			}
			auto* values = matrix.data() + 8;
			auto* header = reinterpret_cast<std::byte*>(work.data()) + 0x350;
			for (void* to : {static_cast<void*>(header), static_cast<void*>(matrix.data())})
			{
				At<void*>(to, 0) = values;
				At<int>(to, 8) = 6;
				At<int>(to, 12) = 6;
				At<int>(to, 16) = 8;
			}

			std::array<float, 8> speeds;
			fill(speeds);
			using MassMatrixFn = void (*)(void*, void*, void*, float*);
			for (std::size_t i = 0; i < 2; ++i)
				reinterpret_cast<MassMatrixFn>(sites.massMatrix)(cores[i].data(), reinterpret_cast<std::byte*>(work.data()) + 0x430 + i * 0x18, header, speeds.data());
			see(speeds.data(), speeds.size());
			see(values, 64);
			for (const auto& one : turned)
				see(one.data(), one.size());

			using StepFn = void (*)(void*, void*, void*, float, float);
			for (int turn = 0; turn < 3; ++turn)
			{
				const float strength = OneFloat(numbers), damping = OneFloat(numbers);
				reinterpret_cast<StepFn>(sites.step)(constraint.data(), nullptr, work.data(), strength, damping);
				see(work.data(), 0x350 / 4);
				see(cores[0].data(), CoreFloats);
				see(cores[1].data(), CoreFloats);
			}

			// the matrix as it came out, or something with zeros on its diagonal
			if (round % 3 == 0)
				values[(numbers.random() % 6) * 9] = 0.0f;
#if defined(_WIN32)
			std::array<float, 64> inverse{};
			const int size = 5 + round % 2;
			reinterpret_cast<void (*)(float*, int, int, float*)>(sites.invert)(values, 8, size, inverse.data());
			see(inverse.data(), inverse.size());
#else
			reinterpret_cast<int (*)(void*, float)>(sites.invert)(matrix.data(), 0.0f);
#endif
			see(values, 64);
		}
		return seen;
	}
}

TEST(PhysicsSpeedups, WeldLikeTheDll)
{
	if (!LoadPhysics())
		GTEST_SKIP() << "no vphysics";
	auto sites = WeldSites::Locate(Image());
	ASSERT_TRUE(sites) << sites.error();
	constexpr int Rounds = 20000;
	const auto stock = PlayWelds(*sites, Rounds);
	auto applied = WeldPatch().Apply(Image());
	ASSERT_TRUE(applied) << applied.error();
	const auto ours = PlayWelds(*sites, Rounds);
	WeldPatch::Remove();
	ASSERT_EQ(stock.size(), ours.size());
	const auto at = std::ranges::mismatch(stock, ours).in1 - stock.begin();
	EXPECT_EQ(at, std::ssize(stock)) << std::hex << stock[at] << " " << ours[at] << std::dec << " round " << at / (std::ssize(stock) / Rounds) << ", value " << at % (std::ssize(stock) / Rounds);
	// most of it are numbers
	EXPECT_GT(std::ranges::count_if(stock, [](std::uint32_t value) { return value != 0 && value != 0x7FC00000u; }), std::ssize(stock) / 2);
}

namespace
{
	/// IVP_Listener_Hull, told when its hull starts over
	struct Listener
	{
		virtual void Unused0() {}
		virtual void Unused1() {}
		virtual void Unused2() {}
		virtual void Reset(float, float) { ++resets; }
		int turn = 0;
		int resets = 0;
	};

	/// Turns of a list, with everything about it but its shortcuts after each
	std::vector<std::uint64_t> PlayList(const EventListSites& sites, unsigned seed, int turns)
	{
		std::vector<std::uint64_t> seen;
		// IVP_Hull_Manager
		alignas(16) std::byte manager[0x40]{};
		std::byte* list = manager + 0x20;
		reinterpret_cast<void* (*)(void*, int)>(sites.construct)(list, 8);
		std::vector<Listener> listeners(static_cast<std::size_t>(turns));
		std::mt19937 random(seed);
		std::uniform_real_distribution<float> unit(0.0f, 100.0f);
		std::vector<std::uint32_t> live;
		const float nan = std::numeric_limits<float>::quiet_NaN();
		auto entry = [&](std::uint32_t at) { return At<std::byte*>(list, 8) + std::size_t{at} * 24; };
		for (int turn = 0; turn < turns; ++turn)
		{
			// some stay short, and get their index and lose it all the time
			const int period = seed % 4 == 1 ? 200 : 6000;
			const int wanted = turn % period < period / 2 ? 7 : 3;
			const auto roll = random() % 1000;
			if (live.empty() || static_cast<int>(random() % 10) < wanted)
			{
				float value = seed % 3 == 0 ? std::floor(unit(random)) : unit(random);
				if (seed % 5 == 4 && roll == 0)
					value = nan;
				// into an empty list it crashes the DLL
				if (seed % 7 == 6 && roll < 20 && !live.empty())
					value = std::numeric_limits<float>::infinity();
				auto& listener = listeners[static_cast<std::size_t>(turn)];
				listener.turn = turn;
				live.push_back(reinterpret_cast<std::uint32_t (*)(void*, void*, float)>(sites.add)(list, &listener, value));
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
				// a lot, or so little that only the smallest values notice
				At<float>(manager, 0x10) = turn % 3 == 0 ? unit(random) * 1e-7f : unit(random);
				reinterpret_cast<void (*)(void*)>(sites.resetHull)(manager);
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
					const auto* listener = At<const Listener*>(entry(at), 16);
					seen.push_back(std::uint64_t{static_cast<std::uint32_t>(listener->turn)} << 32 | static_cast<std::uint32_t>(listener->resets));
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
	const auto counts = EventListPatch::Counts();
	EventListPatch::Remove();
	EXPECT_GT(counts.placed, 100000);
	EXPECT_EQ(counts.lost, 0);
}

TEST(PhysicsSpeedups, IndexKeepsTheOrder)
{
	constexpr auto None = EventListIndex::None;
	for (unsigned seed = 0; seed < 6; ++seed)
	{
		// short and long
		const auto capacity = static_cast<std::uint16_t>(seed % 2 == 0 ? 640 : 6000);
		std::mt19937 random(seed);
		std::vector<event_list::Entry> entries(capacity);
		event_list::List list{};
		list.capacity = capacity;
		list.entries = entries.data();
		list.first = None;
		std::vector<std::uint16_t> order, unused;
		for (int i = capacity; i-- > 0;)
			unused.push_back(static_cast<std::uint16_t>(i));
		std::ranges::shuffle(unused, random);
		auto value = [&](std::uint16_t entry) { return entries[entry].value; };

		auto index = std::make_unique<EventListIndex>();
		ASSERT_TRUE(index->Fill(list));
		ASSERT_TRUE(index->HasRoom(list));
		for (int turn = 0; turn < 30000; ++turn)
		{
			if (order.empty() || (!unused.empty() && random() % 100 < (turn % 8000 < 5000 ? 60u : 40u)))
			{
				const std::uint16_t entry = unused.back();
				unused.pop_back();
				// many are the same
				const float at = static_cast<float>(random() % 3000) * (seed < 4 ? 1.0f : 0.01f) - 500.0f;
				const auto place = std::ranges::partition_point(order, [&](std::uint16_t other) { return value(other) < at; }) - order.begin();
				const auto next = static_cast<std::size_t>(place) < order.size() ? order[static_cast<std::size_t>(place)] : None;
				const auto previous = place > 0 ? order[static_cast<std::size_t>(place) - 1] : None;
				if (place == 0)
				{
					index->InsertFirst(entry, at);
				}
				else
				{
					const auto found = index->Insert(list, entry, at);
					ASSERT_EQ(found.next, next);
					ASSERT_EQ(found.previous, previous);
				}
				entries[entry].value = at;
				entries[entry].next = next;
				entries[entry].previous = previous;
				if (previous != None)
					entries[previous].next = entry;
				else
					list.first = entry;
				if (next != None)
					entries[next].previous = entry;
				order.insert(order.begin() + place, entry);
			}
			else
			{
				const auto at = random() % order.size();
				const std::uint16_t entry = order[at];
				index->Remove(list, entry);
				const auto [next, previous] = std::pair{entries[entry].next, entries[entry].previous};
				if (previous != None)
					entries[previous].next = next;
				else
					list.first = next;
				if (next != None)
					entries[next].previous = previous;
				order.erase(order.begin() + static_cast<std::ptrdiff_t>(at));
				unused.push_back(entry);
			}
			if (turn % 500 == 0)
			{
				const float by = static_cast<float>(random() % 100) * 0.37f;
				index->Lower(by);
				for (auto entry : order)
					entries[entry].value -= by;
			}
			if (turn % 1700 == 0)
				ASSERT_TRUE(index->Fill(list));
			if (!order.empty())
				ASSERT_EQ(index->First(order[0]), value(order[0]));
		}
	}
	// it says no to a NaN
	std::array<event_list::Entry, 2> entries{};
	event_list::List list{};
	list.capacity = 2;
	list.entries = entries.data();
	entries[0].next = 1;
	entries[1].next = None;
	EventListIndex index;
	EXPECT_TRUE(index.Fill(list));
	entries[1].value = std::numeric_limits<float>::quiet_NaN();
	EXPECT_FALSE(index.Fill(list));
	// or to a list a NaN has mixed up
	entries[1].value = -1.0f;
	EXPECT_FALSE(index.Fill(list));
}

#if !defined(_WIN32)
namespace gmx::vphysics::test
{
	void* CreateEnvironment()
	{
		constexpr int CreateEnvironmentSlot = 5, ParseSurfaceDataSlot = 2;
		static const bool surfaces = [] {
			auto* props = PhysicsInterfaces().surfaceProps;
			Virtual<int (*)(void*, const char*, const char*)>(props, ParseSurfaceDataSlot)(props, "test",
				"\"default\" { \"density\" \"2000\" \"elasticity\" \"0.25\" \"friction\" \"0.8\" }");
			return true;
		}();
		auto* physics = PhysicsInterfaces().physics;
		return surfaces ? Virtual<void* (*)(void*)>(physics, CreateEnvironmentSlot)(physics) : nullptr;
	}

	void DestroyEnvironment(void* environment)
	{
		auto* physics = PhysicsInterfaces().physics;
		Virtual<void (*)(void*, void*)>(physics, PhysicsSlots().destroyEnvironment)(physics, environment);
	}

	void DestroyCollide(void* collide)
	{
		auto* collision = PhysicsInterfaces().collision;
		Virtual<void (*)(void*, void*)>(collision, PhysicsSlots().destroyCollide)(collision, collide);
	}

	/// ivp_rand's: imul eax, [seed], 75 (vphysics_srv.so 0x110540 in 2026.09.17)
	std::uint32_t* RandomSeed()
	{
		auto code = Image().code;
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
}
#endif

namespace
{
	/// GCC's vtables have two destructors at the start
#if defined(_WIN32)
	constexpr int Later = 0;
#else
	constexpr int Later = 1;
#endif

	/// Bowls of many pieces jammed into each other, with everything about them after every step
	class Bowls
	{
	public:
		Bowls(unsigned seed, int count, float speed) : random_(seed), environment_(vphysics::test::CreateEnvironment())
		{
			constexpr int SetGravitySlot = 3 + Later, CreatePolyObjectSlot = 7 + Later, WakeSlot = 24 + Later, SetVelocitySlot = 49 + Later;
			const Vector3f gravity{0.0f, 0.0f, -600.0f};
			Virtual<void (*)(void*, const Vector3f&)>(environment_, SetGravitySlot)(environment_, gravity);
			const Vector3f below{0.0f, 0.0f, -64.0f}, zero{};
			ObjectParams params;
			Virtual<CreatePolyObjectFn>(environment_, PhysicsSlots().createPolyObjectStatic)(environment_, Floor(), 0, &below, &zero, &params);
			for (int i = 0; i < count; ++i)
			{
				params.mass = 200.0f;
				params.inertia = 1.0f;
				params.volume = 5000.0f;
				const Vector3f place{Unit(), Unit(), 30.0f + 7.0f * static_cast<float>(i)}, angles{Unit(), 30.0f * Unit(), Unit()};
				auto* bowl = Virtual<CreatePolyObjectFn>(environment_, CreatePolyObjectSlot)(environment_, Bowl(), 0, &place, &angles, &params);
				bowls_.push_back(bowl);
				Virtual<void (*)(void*)>(bowl, WakeSlot)(bowl);
				const Vector3f velocity{speed * Unit(), speed * Unit(), speed * Unit()}, turning{speed * Unit(), speed * Unit(), speed * Unit()};
				Virtual<void (*)(void*, const Vector3f*, const Vector3f*)>(bowl, SetVelocitySlot)(bowl, &velocity, &turning);
			}
		}
		~Bowls()
		{
			if (environment_)
				vphysics::test::DestroyEnvironment(environment_);
		}
		Bowls(const Bowls&) = delete;
		Bowls& operator=(const Bowls&) = delete;

		void Step(int step)
		{
			constexpr int SetPositionSlot = 45 + Later, GetPositionSlot = 47 + Later, GetVelocitySlot = 51 + Later;
			// taken away and moved while hits of theirs wait
			if (step % 25 == 24 && bowls_.size() > 3)
			{
				Virtual<DestroyObjectFn>(environment_, PhysicsSlots().destroyObject)(environment_, bowls_[1]);
				bowls_.erase(bowls_.begin() + 1);
			}
			if (step % 10 == 9)
			{
				const Vector3f place{4.0f * Unit(), 4.0f * Unit(), 60.0f}, angles{};
				Virtual<void (*)(void*, const Vector3f&, const Vector3f&, bool)>(bowls_[0], SetPositionSlot)(bowls_[0], place, angles, true);
			}
			Virtual<void (*)(void*, float)>(environment_, PhysicsSlots().simulate)(environment_, 0.015f);
			for (auto* bowl : bowls_)
			{
				std::array<Vector3f, 4> now{};
				Virtual<void (*)(void*, Vector3f*, Vector3f*)>(bowl, GetPositionSlot)(bowl, &now[0], &now[1]);
				Virtual<void (*)(void*, Vector3f*, Vector3f*)>(bowl, GetVelocitySlot)(bowl, &now[2], &now[3]);
				for (const auto& one : now)
					for (float value : {one.x, one.y, one.z})
						seen_.push_back(std::bit_cast<std::uint32_t>(value));
			}
		}

		const std::vector<std::uint32_t>& Seen() const { return seen_; }

	private:
		static constexpr int BoxToConvexSlot = 7 + Later, ConvexesToCollideSlot = 14 + Later;

		float Unit() { return std::uniform_real_distribution<float>(-1.0f, 1.0f)(random_); }

		static void* Floor()
		{
			const Vector3f mins{-2000.0f, -2000.0f, -64.0f}, maxs{2000.0f, 2000.0f, 64.0f};
			static void* floor = [&] {
				auto* collision = PhysicsInterfaces().collision;
				return Virtual<void* (*)(void*, const Vector3f*, const Vector3f*)>(collision, PhysicsSlots().bBoxToCollide)(collision, &mins, &maxs);
			}();
			return floor;
		}
		/// Two rings of boxes and a bottom
		static void* Bowl()
		{
			static void* bowl = [] {
				auto* collision = PhysicsInterfaces().collision;
				std::vector<void*> pieces;
				auto add = [&](float x, float y, float z) {
					const Vector3f mins{x - 5.0f, y - 5.0f, z - 4.0f}, maxs{x + 5.0f, y + 5.0f, z + 4.0f};
					pieces.push_back(Virtual<void* (*)(void*, const Vector3f&, const Vector3f&)>(collision, BoxToConvexSlot)(collision, mins, maxs));
				};
				add(0.0f, 0.0f, 0.0f);
				for (int ring = 0; ring < 2; ++ring)
					for (int i = 0; i < 10; ++i)
					{
						const float angle = 0.6283185f * static_cast<float>(i), radius = 14.0f + 7.0f * static_cast<float>(ring);
						add(radius * std::cos(angle), radius * std::sin(angle), 6.0f + 9.0f * static_cast<float>(ring));
					}
				return Virtual<void* (*)(void*, void**, int)>(collision, ConvexesToCollideSlot)(collision, pieces.data(), static_cast<int>(pieces.size()));
			}();
			return bowl;
		}

		std::mt19937 random_;
		void* environment_;
		std::vector<void*> bowls_;
		std::vector<std::uint32_t> seen_;
	};

	/// Two environments side by side, as a listen server's and its client's
	std::vector<std::vector<std::uint32_t>> PlayBowls()
	{
		std::vector<std::vector<std::uint32_t>> seen;
		for (unsigned seed = 0; seed < 3; ++seed)
		{
			// IVP's random numbers go on from one environment to the next
			if (auto* number = vphysics::test::RandomSeed())
				*number = 1;
			const float speed = seed == 0 ? 20.0f : 900.0f * static_cast<float>(seed);
			Bowls server(seed, 5, speed), client(seed + 50, 3, speed);
			for (int step = 0; step < 45; ++step)
			{
				server.Step(step);
				client.Step(step + 5);
			}
			seen.push_back(server.Seen());
			seen.push_back(client.Seen());
		}
		return seen;
	}
}

namespace
{
	/// IPhysicsCollisionSolver. Big heaps ask it whether to freeze
	class SolveEverything
	{
	public:
		virtual int ShouldCollide(void*, void*, void*, void*) { return 1; }
		virtual int ShouldSolvePenetration(void*, void*, void*, void*, float) { return 1; }
		virtual bool ShouldFreezeObject(void*) { return false; }
		virtual int AdditionalCollisionChecksThisTick(int) { return 1000; }
		virtual bool ShouldFreezeContacts(void**, int) { return false; }
	};

	/// Crates packed together, some of them welded, and pushed around. Everything about them after every step
	std::vector<std::uint32_t> PlayCrates(unsigned seed, int across, int high, bool welds, int steps)
	{
		constexpr int SetGravitySlot = 3 + Later, CreatePolyObjectSlot = 7 + Later, CreateFixedConstraintSlot = 17 + Later,
			SetCollisionSolverSlot = 33 + Later, WakeSlot = 24 + Later, GetPositionSlot = 47 + Later, SetVelocitySlot = 49 + Later, GetVelocitySlot = 51 + Later;
		constexpr float Size = 24.0f;
		if (auto* number = vphysics::test::RandomSeed())
			*number = 1;
		std::mt19937 random(seed);
		auto unit = [&] { return std::uniform_real_distribution<float>(-1.0f, 1.0f)(random); };
		auto* collision = PhysicsInterfaces().collision;
		auto box = [&](const Vector3f& half) {
			const Vector3f mins{-half.x, -half.y, -half.z};
			return Virtual<void* (*)(void*, const Vector3f*, const Vector3f*)>(collision, PhysicsSlots().bBoxToCollide)(collision, &mins, &half);
		};
		static void* floor = box({4000.0f, 4000.0f, 64.0f});
		static void* crate = box({Size * 0.5f, Size * 0.5f, Size * 0.5f});
		void* environment = vphysics::test::CreateEnvironment();
		const Vector3f gravity{0.0f, 0.0f, -600.0f}, below{0.0f, 0.0f, -64.0f}, zero{};
		Virtual<void (*)(void*, const Vector3f&)>(environment, SetGravitySlot)(environment, gravity);
		SolveEverything solver;
		Virtual<void (*)(void*, SolveEverything*)>(environment, SetCollisionSolverSlot)(environment, &solver);
		ObjectParams params;
		Virtual<CreatePolyObjectFn>(environment, PhysicsSlots().createPolyObjectStatic)(environment, floor, 0, &below, &zero, &params);
		params.inertia = 1.0f;
		params.volume = 5000.0f;
		std::vector<void*> crates;
		for (int z = 0; z < high; ++z)
			for (int y = 0; y < across; ++y)
				for (int x = 0; x < across; ++x)
				{
					params.mass = 20.0f + 200.0f * std::abs(unit());
					const float gap = welds ? 0.0f : 0.2f;
					const Vector3f place{static_cast<float>(x) * (Size + gap), static_cast<float>(y) * (Size + gap), Size * 0.5f + 0.3f + static_cast<float>(z) * (Size + gap)};
					auto* one = Virtual<CreatePolyObjectFn>(environment, CreatePolyObjectSlot)(environment, crate, 0, &place, &zero, &params);
					Virtual<void (*)(void*)>(one, WakeSlot)(one);
					crates.push_back(one);
				}
		if (welds)
		{
			/// constraint_fixedparams_t
			struct FixedParams
			{
				float attached[3][4];
				float strength = 1.0f;
				float forceLimit = 0.0f;
				float torqueLimit = 0.0f;
				float massScale[2] = {1.0f, 1.0f};
				bool active = true;
			};
			for (int i = 0; i + 1 < static_cast<int>(crates.size()); ++i)
				for (int step : {1, across, across * across})
				{
					const int x = i % across, y = i / across % across;
					const auto other = static_cast<std::size_t>(i + step);
					if (other >= crates.size() || random() % 5 == 0 || (step == 1 && x + 1 == across) || (step == across && y + 1 == across))
						continue;
					const float away[3] = {step == 1 ? Size : 0.0f, step == across ? Size : 0.0f, step > across ? Size : 0.0f};
					FixedParams fixed{};
					for (int row = 0; row < 3; ++row)
					{
						fixed.attached[row][row] = 1.0f;
						fixed.attached[row][3] = away[row];
					}
					if (random() % 8 == 0)
						fixed.forceLimit = 5000.0f;
					Virtual<void* (*)(void*, void*, void*, void*, const FixedParams&)>(environment, CreateFixedConstraintSlot)(environment,
						crates[static_cast<std::size_t>(i)], crates[other], nullptr, fixed);
				}
		}
		std::vector<std::uint32_t> seen;
		for (int step = 0; step < steps; ++step)
		{
			if (step % 20 == 5)
				for (auto* one : crates)
				{
					if (random() % 3 != 0)
						continue;
					const Vector3f velocity{150.0f * unit(), 150.0f * unit(), 200.0f * unit()}, turning{90.0f * unit(), 90.0f * unit(), 90.0f * unit()};
					Virtual<void (*)(void*, const Vector3f*, const Vector3f*)>(one, SetVelocitySlot)(one, &velocity, &turning);
				}
			Virtual<void (*)(void*, float)>(environment, PhysicsSlots().simulate)(environment, 0.015f);
			for (auto* one : crates)
			{
				std::array<Vector3f, 4> now{};
				Virtual<void (*)(void*, Vector3f*, Vector3f*)>(one, GetPositionSlot)(one, &now[0], &now[1]);
				Virtual<void (*)(void*, Vector3f*, Vector3f*)>(one, GetVelocitySlot)(one, &now[2], &now[3]);
				for (const auto& vector : now)
					for (float value : {vector.x, vector.y, vector.z})
						seen.push_back(std::bit_cast<std::uint32_t>(value));
			}
		}
		vphysics::test::DestroyEnvironment(environment);
		return seen;
	}

	/// The same crates with a patch and without
	template <class OurPatch>
	void ExpectSameCrates(bool welds)
	{
		struct Heap
		{
			unsigned seed;
			int across, high, steps;
		};
		// welds are slower
		const auto heaps = welds ? std::array<Heap, 3>{{{1, 4, 2, 40}, {2, 3, 3, 40}, {3, 5, 1, 60}}} : std::array<Heap, 3>{{{1, 6, 2, 60}, {2, 3, 4, 90}, {3, 8, 1, 60}}};
		std::vector<std::vector<std::uint32_t>> stock;
		for (const auto& heap : heaps)
			stock.push_back(PlayCrates(heap.seed, heap.across, heap.high, welds, heap.steps));
		ASSERT_TRUE(PlayCrates(heaps[0].seed, heaps[0].across, heaps[0].high, welds, heaps[0].steps) == stock[0]) << "the DLL's own again";
		auto applied = OurPatch().Apply(Image());
		ASSERT_TRUE(applied) << applied.error();
		for (std::size_t i = 0; i < heaps.size(); ++i)
		{
			const auto ours = PlayCrates(heaps[i].seed, heaps[i].across, heaps[i].high, welds, heaps[i].steps);
			ASSERT_EQ(ours.size(), stock[i].size());
			EXPECT_TRUE(ours == stock[i]) << "heap " << i << " from value " << (std::ranges::mismatch(ours, stock[i]).in1 - ours.begin());
		}
	}
}

#if defined(_WIN32)
TEST(PhysicsSpeedups, PileUpLikeTheDll)
{
	if (!LoadPhysics())
		GTEST_SKIP() << "no vphysics";
	ExpectSameCrates<StepMemoryPatch>(false);
	EXPECT_GT(StepMemoryPatch::Counts().kept, 100);
	StepMemoryPatch::Remove();
}
#endif

TEST(PhysicsSpeedups, HoldTogetherLikeTheDll)
{
	if (!LoadPhysics())
		GTEST_SKIP() << "no vphysics";
	ExpectSameCrates<WeldPatch>(true);
	WeldPatch::Remove();
}

TEST(PhysicsSpeedups, PredictHitsLikeTheDll)
{
	if (!LoadPhysics())
		GTEST_SKIP() << "no vphysics";
	auto stock = PlayBowls();
	ASSERT_EQ(stock, PlayBowls()) << "the DLL's own again";
	auto lists = EventListPatch().Apply(Image());
	ASSERT_TRUE(lists) << lists.error();
	auto applied = HitSolverPatch().Apply(Image());
	ASSERT_TRUE(applied) << applied.error();
	HitSolverPatch::CheckPaces(true);
	auto ours = PlayBowls();
	HitSolverPatch::CheckPaces(false);
	const auto counts = HitSolverPatch::Counts();
	const auto places = EventListPatch::Counts();
	HitSolverPatch::Remove();
	EventListPatch::Remove();
	EXPECT_GT(places.placed, 10000);
	EXPECT_EQ(places.lost, 0);
	ASSERT_EQ(stock.size(), ours.size());
	for (std::size_t i = 0; i < stock.size(); ++i)
		EXPECT_TRUE(stock[i] == ours[i]) << "environment " << i << " from value " << (std::ranges::mismatch(stock[i], ours[i]).in1 - stock[i].begin()) << " of " << stock[i].size();
	EXPECT_GT(counts.waited, 10000);
	EXPECT_GT(counts.workedOut, 0);
	EXPECT_GT(counts.paces, 10000);
	EXPECT_EQ(counts.wrongPaces, 0);
	// they go with their environment
	EXPECT_EQ(counts.waiting, 0);
}

namespace
{
	/// Boxes, lumps of points and models of many pieces
	std::vector<void*> Collides(std::mt19937& random)
	{
		constexpr int ConvexFromVertsSlot = 1 + Later, BoxToConvexSlot = 7 + Later, ConvexesToCollideSlot = 14 + Later;
		auto* collision = PhysicsInterfaces().collision;
		auto unit = [&] { return std::uniform_real_distribution<float>(-1.0f, 1.0f)(random); };
		auto lump = [&](int points, float size, const Vector3f& middle) {
			std::vector<Vector3f> places(static_cast<std::size_t>(points));
			std::vector<Vector3f*> pointers;
			for (auto& place : places)
			{
				const float x = unit(), y = unit(), z = unit(), out = size / std::max(std::sqrt(x * x + y * y + z * z), 0.01f);
				place = {middle.x + x * out, middle.y + y * out, middle.z + z * out};
				pointers.push_back(&place);
			}
			return Virtual<void* (*)(void*, Vector3f**, int)>(collision, ConvexFromVertsSlot)(collision, pointers.data(), points);
		};
		auto box = [&](const Vector3f& middle, const Vector3f& half) {
			const Vector3f mins{middle.x - half.x, middle.y - half.y, middle.z - half.z}, maxs{middle.x + half.x, middle.y + half.y, middle.z + half.z};
			return Virtual<void* (*)(void*, const Vector3f&, const Vector3f&)>(collision, BoxToConvexSlot)(collision, mins, maxs);
		};
		std::vector<void*> collides;
		auto add = [&](std::vector<void*> pieces) {
			std::erase(pieces, nullptr);
			if (!pieces.empty())
				collides.push_back(Virtual<void* (*)(void*, void**, int)>(collision, ConvexesToCollideSlot)(collision, pieces.data(), static_cast<int>(pieces.size())));
		};
		for (int i = 0; i < 40; ++i)
			add({box({}, {4.0f + 8.0f * static_cast<float>(i % 7), 24.0f, 2.0f})});
		// one with its bottom at 0
		add({box({0.0f, 0.0f, 8.0f}, {16.0f, 16.0f, 8.0f})});
		for (int points : {4, 5, 7, 8, 13, 20, 33, 60, 100, 127, 160, 260})
			for (int i = 0; i < 4; ++i)
				add({lump(points, 10.0f + 90.0f * std::abs(unit()), {40.0f * unit(), 40.0f * unit(), 40.0f * unit()})});
		for (int i = 0; i < 40; ++i)
		{
			std::vector<void*> pieces;
			for (int piece = 0; piece < 2 + i; ++piece)
			{
				const Vector3f middle{200.0f * unit(), 200.0f * unit(), 60.0f * unit()};
				pieces.push_back(piece % 3 == 0 ? box(middle, {6.0f, 6.0f, 6.0f}) : lump(6 + piece % 40, 12.0f, middle));
			}
			add(std::move(pieces));
		}
		// close together, as a crew member's
		for (int i = 0; i < 20; ++i)
		{
			std::vector<void*> pieces;
			for (int piece = 0; piece < 15; ++piece)
				pieces.push_back(lump(20, 5.0f + 4.0f * std::abs(unit()), {12.0f * unit(), 12.0f * unit(), 30.0f * unit()}));
			add(std::move(pieces));
		}
		return collides;
	}
}

namespace
{
	/// Boxes around the collides, moved and not, from the DLL and then from GMX
	CollideBoundsCounts CompareBoxes(const std::vector<void*>& collides, int each, std::mt19937& random)
	{
		constexpr int CollideBoundsSlot = 23 + Later;
		auto* collision = PhysicsInterfaces().collision;
		auto unit = [&] { return std::uniform_real_distribution<float>(-1.0f, 1.0f)(random); };
		struct Case
		{
			void* collide;
			Vector3f origin, angles;
			std::array<Vector3f, 2> stock{}, ours{};
		};
		std::vector<Case> cases;
		for (auto* collide : collides)
		{
			for (int i = 0; i < each; ++i)
			{
				Case one{.collide = collide, .origin = {}, .angles = {180.0f * unit(), 180.0f * unit(), 180.0f * unit()}};
				if (i % 5 == 0)
					one.angles = {90.0f * static_cast<float>(i % 4), 90.0f * static_cast<float>(i / 5 % 4), 45.0f * static_cast<float>(i / 20)};
				if (i % 2 == 1)
					one.origin = i % 3 == 0 ? Vector3f{15000.0f * unit(), 15000.0f * unit(), 15000.0f * unit()} : Vector3f{0.0f, unit(), -0.0f};
				if (i == 50)
					one.angles.x = std::numeric_limits<float>::quiet_NaN();
				if (i == 51)
					one.origin.y = std::numeric_limits<float>::infinity();
				cases.push_back(one);
			}
		}
		auto ask = [&](std::array<Vector3f, 2> Case::*into) {
			for (auto& one : cases)
				Virtual<void (*)(void*, Vector3f*, Vector3f*, void*, const Vector3f*, const Vector3f*)>(collision, CollideBoundsSlot)(collision, &(one.*into)[0],
					&(one.*into)[1], one.collide, &one.origin, &one.angles);
		};
		ask(&Case::stock);
		auto applied = CollideBoundsPatch().Apply(Image());
		EXPECT_TRUE(applied) << applied.error();
		ask(&Case::ours);
		const auto counts = CollideBoundsPatch::Counts();
		CollideBoundsPatch::Remove();
		int wrong = 0;
		for (std::size_t i = 0; i < cases.size(); ++i)
		{
			const auto& [collide, origin, angles, stock, ours] = cases[i];
			if (std::memcmp(&stock, &ours, sizeof(stock)) == 0 || ++wrong > 10)
				continue;
			ADD_FAILURE() << "case " << i << ": " << stock[0].x << " " << stock[0].y << " " << stock[0].z << " to " << stock[1].x << " " << stock[1].y << " " << stock[1].z
				<< " and " << ours[0].x << " " << ours[0].y << " " << ours[0].z << " to " << ours[1].x << " " << ours[1].y << " " << ours[1].z;
		}
		EXPECT_EQ(wrong, 0) << "of " << cases.size();
		return counts;
	}
}

TEST(PhysicsSpeedups, BoxCollidesLikeTheDll)
{
	if (!LoadPhysics())
		GTEST_SKIP() << "no vphysics";
	std::mt19937 random(7);
	const auto collides = Collides(random);
	const auto counts = CompareBoxes(collides, 60, random);
	EXPECT_GT(counts.ours, 6000);
	// pieces of too many points, and broken places
	EXPECT_GT(counts.theirs, 0);
	for (auto* collide : collides)
		vphysics::test::DestroyCollide(collide);
}

/// GMX_TEST_PHY_DIR: a folder of .phy files
TEST(PhysicsSpeedups, BoxModelsLikeTheDll)
{
	const char* folder = std::getenv("GMX_TEST_PHY_DIR");
	if (!folder || !LoadPhysics())
		GTEST_SKIP() << "no models";
	constexpr int UnserializeCollideSlot = 19 + Later;
	auto* collision = PhysicsInterfaces().collision;
	std::mt19937 random(11);
	int files = 0, solids = 0, ours = 0, theirs = 0;
	std::vector<void*> collides;
	// many at once: putting the patch in searches the whole DLL
	auto compare = [&] {
		solids += static_cast<int>(collides.size());
		const auto counts = CompareBoxes(collides, 24, random);
		ours += counts.ours;
		theirs += counts.theirs;
		for (auto* collide : collides)
			vphysics::test::DestroyCollide(collide);
		collides.clear();
	};
	for (const auto& entry : std::filesystem::directory_iterator(folder))
	{
		std::ifstream file(entry.path(), std::ios::binary);
		std::vector<char> bytes((std::istreambuf_iterator<char>(file)), {});
		std::int32_t header[4];
		if (bytes.size() < sizeof(header))
			continue;
		std::memcpy(header, bytes.data(), sizeof(header));
		++files;
		std::size_t at = static_cast<std::size_t>(header[0]);
		for (int i = 0; i < header[2] && at + 4 <= bytes.size(); ++i)
		{
			std::int32_t size;
			std::memcpy(&size, bytes.data() + at, sizeof(size));
			at += 4;
			if (size <= 0 || at + static_cast<std::size_t>(size) > bytes.size())
				break;
			if (auto* collide = Virtual<void* (*)(void*, char*, int, int)>(collision, UnserializeCollideSlot)(collision, bytes.data() + at, size, i))
				collides.push_back(collide);
			at += static_cast<std::size_t>(size);
		}
		if (collides.size() >= 2000)
			compare();
	}
	compare();
	std::printf("%d files, %d solids, %d boxes from GMX, %d from the DLL\n", files, solids, ours, theirs);
	EXPECT_GT(ours, 0);
}
