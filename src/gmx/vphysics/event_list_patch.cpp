#include "gmx/vphysics/event_list_patch.h"

#include "gmx/hooking/detour.h"
#if !defined(_WIN32)
#include "gmx/hooking/linux/keep_registers.h"
#endif
#include "gmx/vphysics/event_list_index.h"
#include "gmx/vphysics/event_list_sites.h"

#include <cmath>
#include <cstddef>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace gmx::vphysics
{
	namespace
	{
		constexpr std::uint16_t None = EventListIndex::None;
		/// Not on the list's own shortcut
		constexpr std::uint16_t NoShortcut = 0xFFFE;

		/// Lists get their index at this many entries, and lose it at the other. Shorter ones are quicker without
		constexpr std::uint32_t IndexFrom = 256;
		constexpr std::uint32_t IndexUntil = 64;

		struct Entry
		{
			std::uint16_t shortcutNext;
			std::uint16_t shortcutPrevious;
			/// While it's free, the next free one
			std::uint16_t next;
			std::uint16_t previous;
			float value;
			std::uint32_t unusedC;
			void* element;
		};
		static_assert(sizeof(Entry) == 24 && offsetof(Entry, value) == 8 && offsetof(Entry, element) == 16);

		/// IVP_U_Min_List
		struct List
		{
			std::uint16_t capacity;
			std::uint16_t free;
			/// Padding in IVP's. Which index it has, from 1
			std::uint32_t index;
			Entry* entries;
			float smallest;
			std::uint32_t firstShortcut;
			std::uint32_t first;
			std::uint32_t count;
		};
		static_assert(sizeof(List) == 32 && offsetof(List, entries) == 8 && offsetof(List, smallest) == 16 && offsetof(List, first) == 24);

		using ConstructFn = List* (*)(List* list, int capacity);
		using AddFn = std::uint32_t (*)(List* list, void* element, float value);
		using RemoveFn = void (*)(List* list, std::uint32_t entry);

		struct Indexed
		{
			const List* list = nullptr;
			EventListIndex index;
		};

		struct State
		{
			std::vector<Detour> detours;
			ConstructFn construct = nullptr;
			AddFn add = nullptr;
			RemoveFn remove = nullptr;
			std::vector<std::unique_ptr<Indexed>> indexes;
			std::vector<std::uint32_t> unused;
		};

		std::optional<State>& Installed()
		{
			static std::optional<State> state;
			return state;
		}

		/// What's in Installed. The hooks run too often to go through its static
		State* active = nullptr;

		void Drop(State& state, List* list)
		{
			auto& indexed = *state.indexes[list->index - 1];
			indexed.list = nullptr;
			indexed.index.Clear();
			state.unused.push_back(list->index);
			list->index = 0;
		}

		void MakeIndex(State& state, List* list)
		{
			if (state.unused.empty())
			{
				state.indexes.push_back(std::make_unique<Indexed>());
				state.unused.push_back(static_cast<std::uint32_t>(state.indexes.size()));
			}
			list->index = state.unused.back();
			state.unused.pop_back();
			auto& indexed = *state.indexes[list->index - 1];
			indexed.list = list;
			for (std::uint32_t at = list->first; at != None; at = list->entries[at].next)
			{
				// nothing is before or after a NaN
				if (std::isnan(list->entries[at].value))
				{
					Drop(state, list);
					return;
				}
				indexed.index.Insert(static_cast<std::uint16_t>(at), None);
			}
		}

		/// Its index, if it has one that fits
		EventListIndex* IndexOf(State& state, List* list)
		{
			// another list's
			if (list->index > state.indexes.size() || state.indexes[list->index - 1]->list != list)
			{
				list->index = 0;
				return nullptr;
			}
			auto& index = state.indexes[list->index - 1]->index;
			if (static_cast<std::uint32_t>(index.Size()) == list->count)
				return &index;
			Drop(state, list);
			return nullptr;
		}

		List* ConstructHook(List* list, int capacity)
		{
			list->index = 0;
			return active->construct(list, capacity);
		}

		std::uint32_t AddHook(List* list, void* element, float value)
		{
			auto& state = *active;
			auto* index = list->index ? IndexOf(state, list) : nullptr;
			if (!index)
			{
				auto added = state.add(list, element, value);
				if (list->count >= IndexFrom && list->count % IndexFrom == 0)
					MakeIndex(state, list);
				return added;
			}

			// a new first one, a NaN, or no room: IVP's own is quick at the first, and has to do the rest
			if (!(value > list->smallest) || list->free == None)
			{
				auto added = state.add(list, element, value);
				if (std::isnan(value) || std::isnan(list->smallest) || !index->Insert(static_cast<std::uint16_t>(added), list->entries[added].next))
					Drop(state, list);
				return added;
			}

			auto* entries = list->entries;
			std::uint16_t next = index->Find([&](std::uint16_t entry) { return value > entries[entry].value; });
			// the first one is before it, so there's always one in front
			std::uint16_t at = list->free;
			auto& entry = entries[at];
			index->Insert(at, next);
			++list->count;
			list->free = entry.next;
			entry.shortcutNext = NoShortcut;
			entry.value = value;
			entry.element = element;
			entry.next = next;
			if (next != None)
			{
				entry.previous = entries[next].previous;
				entries[next].previous = at;
			}
			else
			{
				entry.previous = index->Before(at);
			}
			entries[entry.previous].next = at;
			return at;
		}

		void RemoveHook(List* list, std::uint32_t entry)
		{
			auto& state = *active;
			if (list->index)
			{
				auto* index = IndexOf(state, list);
				if (index && (!index->Remove(static_cast<std::uint16_t>(entry)) || list->count <= IndexUntil))
					Drop(state, list);
			}
			state.remove(list, entry);
		}

		/// What goes in place of the DLL's function
		template <auto Hook>
		void* Replacement()
		{
#if defined(_WIN32)
			return reinterpret_cast<void*>(Hook);
#else
			return reinterpret_cast<void*>(&KeepRegisters<Hook>);
#endif
		}
	}

	std::expected<EventListSites, std::string> EventListSites::Locate(const ModuleImage& image)
	{
		EventListSites found;
		for (auto [site, address] : {
				 std::pair{&sites::EventListConstruct, &found.construct},
				 {&sites::EventListAdd, &found.add},
				 {&sites::EventListRemove, &found.remove},
			 })
		{
			auto at = site->Resolve(image);
			if (!at)
				return std::unexpected(at.error());
			*address = at->Address();
		}
		return found;
	}

	std::expected<void, std::string> EventListPatch::Apply(const ModuleImage& image)
	{
		auto found = EventListSites::Locate(image);
		if (!found)
			return std::unexpected(found.error());
		auto& state = Installed();
		state.emplace();
		active = &*state;
		auto hook = [&](std::uintptr_t target, void* replacement, auto& original) -> std::expected<void, std::string> {
			auto detour = Detour::Create(reinterpret_cast<void*>(target), replacement);
			if (!detour)
				return std::unexpected(detour.error());
			original = detour->Original<std::remove_reference_t<decltype(original)>>();
			state->detours.push_back(std::move(*detour));
			return {};
		};
		for (auto hooked : {
				 hook(found->construct, Replacement<&ConstructHook>(), state->construct),
				 hook(found->add, Replacement<&AddHook>(), state->add),
				 hook(found->remove, Replacement<&RemoveHook>(), state->remove),
			 })
		{
			if (!hooked)
			{
				state.reset();
				return hooked;
			}
		}
		for (auto& detour : state->detours)
		{
			if (auto enabled = detour.Enable(); !enabled)
			{
				state.reset();
				return enabled;
			}
		}
		return {};
	}

	void EventListPatch::Remove()
	{
		Installed().reset();
		active = nullptr;
	}
}
