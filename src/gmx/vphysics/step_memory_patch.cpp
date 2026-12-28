#include "gmx/vphysics/step_memory_patch.h"

#include "gmx/hooking/detour.h"
#include "gmx/vphysics/step_memory_sites.h"

#include <algorithm>
#include <chrono>
#include <mutex>
#include <optional>
#include <utility>
#include <vector>

namespace gmx::vphysics
{
	namespace
	{
		struct Block
		{
			Block* next;
		};

		/// IVP_U_Memory
		struct Memory
		{
			/// Never given back
			Block* first;
			/// The newest, each points at the one before it
			Block* last;
			std::byte* begin;
			std::byte* end;
			int transactions;
			std::uint32_t outsideSize;
		};
		static_assert(offsetof(Memory, last) == 0x8 && offsetof(Memory, begin) == 0x10 && offsetof(Memory, end) == 0x18 && offsetof(Memory, outsideSize) == 0x24);

		/// What a block has room for unless more is asked for
		constexpr std::uint32_t SmallestRoom = 0x7FD0;
		/// More than this is left to the DLL
		constexpr std::uint32_t LargestRoom = 0x40000000;
		constexpr double SecondsKept = 10.0;
		/// Looks at the time once in this many
		constexpr unsigned CallsBetweenLooks = 256;

		using Clock = std::chrono::steady_clock;
		using NewBlockFn = std::byte* (*)(Memory* memory, std::uint32_t size);
		using GiveBackFn = void (*)(Memory* memory);

		struct Known
		{
			Block* block;
			std::uint32_t room;
			bool waiting;
			Clock::time_point since;
		};

		struct State
		{
			std::vector<Detour> detours;
			NewBlockFn newBlock = nullptr;
			GiveBackFn giveBack = nullptr;
			std::mutex mutex;
			/// Every block made for these, there are only a few
			std::vector<Known> blocks;
			long long kept = 0;
			long long made = 0;
			unsigned calls = 0;
		};

		std::optional<State>& Installed()
		{
			static std::optional<State> state;
			return state;
		}

		/// What's in Installed. The hooks run too often to go through its static
		State* active = nullptr;

		std::byte* Data(Block* block)
		{
			return reinterpret_cast<std::byte*>((reinterpret_cast<std::uintptr_t>(block) + 0x27) & ~std::uintptr_t{0x1F});
		}

		/// Through the DLL's own, on a memory with nothing but this block
		void Free(State& state, Block* block)
		{
			block->next = nullptr;
			Memory memory{.first = nullptr, .last = block, .begin = nullptr, .end = nullptr, .transactions = 0, .outsideSize = 0};
			state.giveBack(&memory);
		}

		void Drop(State& state, double seconds)
		{
			const auto now = Clock::now();
			std::erase_if(state.blocks, [&](const Known& known) {
				if (!known.waiting || std::chrono::duration<double>(now - known.since).count() < seconds)
					return false;
				Free(state, known.block);
				return true;
			});
		}

		std::byte* NewBlockHook(Memory* memory, std::uint32_t size)
		{
			auto& state = *active;
			// its first block stays with it
			if (!memory->last || size > LargestRoom)
				return state.newBlock(memory, size);
			const std::uint32_t used = (size + 0x1F) & ~0x1Fu, room = std::max(used, SmallestRoom);
			std::scoped_lock lock(state.mutex);
			// the smallest with enough room, or the largest without
			Known* best = nullptr;
			Known* outgrown = nullptr;
			for (auto& known : state.blocks)
			{
				if (!known.waiting)
					continue;
				if (known.room >= room && known.room / 2 <= room && (!best || known.room < best->room))
					best = &known;
				if (known.room < room && known.room >= room / 2 && (!outgrown || known.room > outgrown->room))
					outgrown = &known;
			}
			if (best)
			{
				++state.kept;
				best->waiting = false;
				best->block->next = memory->last;
				memory->last = best->block;
			}
			else
			{
				if (outgrown)
				{
					Free(state, outgrown->block);
					state.blocks.erase(state.blocks.begin() + (outgrown - state.blocks.data()));
				}
				++state.made;
				// a pile that grows doesn't need new ones every step
				const std::uint32_t made = room == SmallestRoom ? room : (room + room / 4 + 0xFFF) & ~0xFFFu;
				state.newBlock(memory, made);
				// gone with its memory, and made again in the same place
				std::erase_if(state.blocks, [&](const Known& known) { return known.block == memory->last; });
				state.blocks.push_back({memory->last, made, false, {}});
			}
			// it ends where it would have, not at its real end
			auto* data = Data(memory->last);
			memory->begin = data + used;
			memory->end = data + room;
			return data;
		}

		void GiveBackHook(Memory* memory)
		{
			auto& state = *active;
			if (++state.calls % CallsBetweenLooks == 0)
			{
				std::scoped_lock lock(state.mutex);
				Drop(state, SecondsKept);
			}
			if (memory->last != memory->first)
			{
				std::scoped_lock lock(state.mutex);
				const auto now = Clock::now();
				// the ones it doesn't know stay for the DLL to free
				Block** link = &memory->last;
				while (*link && *link != memory->first)
				{
					auto* block = *link;
					auto known = std::ranges::find(state.blocks, block, &Known::block);
					if (known == state.blocks.end())
					{
						link = &block->next;
						continue;
					}
					*link = block->next;
					known->waiting = true;
					known->since = now;
				}
			}
			state.giveBack(memory);
		}
	}

	std::expected<StepMemorySites, std::string> StepMemorySites::Locate(const ModuleImage& image)
	{
		StepMemorySites found;
		for (auto [site, address] : {
				 std::pair{&sites::StepMemoryNewBlock, &found.newBlock},
				 {&sites::StepMemoryGiveBack, &found.giveBack},
			 })
		{
			auto at = site->Resolve(image);
			if (!at)
				return std::unexpected(at.error());
			*address = at->Address();
		}
		return found;
	}

	std::expected<void, std::string> StepMemoryPatch::Apply(const ModuleImage& image)
	{
		auto found = StepMemorySites::Locate(image);
		if (!found)
			return std::unexpected(found.error());
		auto& state = Installed();
		state.emplace();
		auto hook = [&](std::uintptr_t target, auto replacement, auto& original) -> std::expected<void, std::string> {
			auto detour = Detour::Create(reinterpret_cast<void*>(target), reinterpret_cast<void*>(replacement));
			if (!detour)
				return std::unexpected(detour.error());
			original = detour->Original<std::remove_reference_t<decltype(original)>>();
			state->detours.push_back(std::move(*detour));
			return {};
		};
		for (auto hooked : {
				 hook(found->newBlock, &NewBlockHook, state->newBlock),
				 hook(found->giveBack, &GiveBackHook, state->giveBack),
			 })
		{
			if (!hooked)
			{
				state.reset();
				return hooked;
			}
		}
		active = &*state;
		for (auto& detour : state->detours)
		{
			if (auto enabled = detour.Enable(); !enabled)
			{
				Remove();
				return enabled;
			}
		}
		return {};
	}

	StepMemoryCounts StepMemoryPatch::Counts()
	{
		StepMemoryCounts counts;
		if (!active)
			return counts;
		std::scoped_lock lock(active->mutex);
		counts.kept = active->kept;
		counts.made = active->made;
		for (const auto& known : active->blocks)
		{
			if (!known.waiting)
				continue;
			++counts.waiting;
			counts.waitingBytes += known.room;
		}
		return counts;
	}

	void StepMemoryPatch::DropAfter(double seconds)
	{
		if (!active)
			return;
		std::scoped_lock lock(active->mutex);
		Drop(*active, seconds);
	}

	void StepMemoryPatch::Remove()
	{
		DropAfter(0.0);
		Installed().reset();
		active = nullptr;
	}
}
