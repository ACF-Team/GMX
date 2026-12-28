#include "gmx/vphysics/event_list_patch.h"

#include "gmx/hooking/detour.h"
#if !defined(_WIN32)
#include "gmx/hooking/linux/keep_registers.h"
#endif
#include "gmx/vphysics/event_list.h"
#include "gmx/vphysics/event_list_index.h"
#include "gmx/vphysics/event_list_sites.h"

#include <cmath>
#include <cstddef>
#include <cstring>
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
		constexpr std::uint32_t IndexFrom = 24;
		constexpr std::uint32_t IndexUntil = 6;

		// where their owners have them
		constexpr std::size_t EnvironmentTimeManager = 0x8;
		constexpr std::size_t TimeManagerList = 0x10;
		constexpr std::size_t TimeManagerBase = 0x28;
		constexpr std::size_t HullManagerList = 0x20;
		constexpr std::size_t HullManagerValue = 0x10;

		using event_list::Entry;
		using event_list::List;

		using ConstructFn = List* (*)(List* list, int capacity);
		using AddFn = std::uint32_t (*)(List* list, void* element, float value);
		using RemoveFn = void (*)(List* list, std::uint32_t entry);
		using StepFn = void (*)(void* event, std::byte* environment);
		using ResetHullFn = void (*)(std::byte* manager);
		using ResetTimeFn = void (*)(std::byte* manager, double time);

		template <class T>
		T Read(const std::byte* base, std::size_t offset)
		{
			T value;
			std::memcpy(&value, base + offset, sizeof(T));
			return value;
		}

		struct Indexed
		{
			const List* list = nullptr;
			EventListIndex index;
		};

		struct State
		{
			EventListSites sites;
			std::vector<Detour> detours;
			ConstructFn construct = nullptr;
			AddFn add = nullptr;
			RemoveFn remove = nullptr;
			StepFn step = nullptr;
			ResetHullFn resetHull = nullptr;
			ResetTimeFn resetTime = nullptr;
			std::size_t stepTime = 0;
			EventListCounts counts;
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
		event_list::Watcher watcher;
		/// Goes into Entry::order
		std::uint32_t entriesEver = 0;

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
			if (!indexed.index.Fill(*list))
				Drop(state, list);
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
			if (index.First(static_cast<std::uint16_t>(list->first)) == list->smallest)
				return &index;
			++state.counts.lost;
			Drop(state, list);
			return nullptr;
		}

		List* ConstructHook(List* list, int capacity)
		{
			list->index = 0;
			auto* constructed = active->construct(list, capacity);
			if (watcher.constructed)
				watcher.constructed(list);
			return constructed;
		}

		std::uint32_t Add(List* list, void* element, float value)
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

			// a new first one, one it doesn't take, or no room: IVP's own is quick at the first, and has to do the rest
			const bool first = !(value > list->smallest);
			if (first || list->free == None || !EventListIndex::Takes(value))
			{
				auto added = state.add(list, element, value);
				if (!EventListIndex::Takes(value))
					Drop(state, list);
				else if (!index->HasRoom(*list))
					index->Fill(*list);
				else if (first)
					index->InsertFirst(static_cast<std::uint16_t>(added), value);
				else
					index->Insert(*list, static_cast<std::uint16_t>(added), value);
				return added;
			}

			auto* entries = list->entries;
			std::uint16_t at = list->free;
			auto& entry = entries[at];
			// the first one is before it, so there's always one in front
			const auto [next, previous] = index->Insert(*list, at, value);
			++state.counts.placed;
			++list->count;
			list->free = entry.next;
			entry.shortcutNext = NoShortcut;
			entry.value = value;
			entry.element = element;
			entry.next = next;
			entry.previous = previous;
			if (next != None)
				entries[next].previous = at;
			entries[previous].next = at;
			return at;
		}

		std::uint32_t AddHook(List* list, void* element, float value)
		{
			auto entry = Add(list, element, value);
			list->entries[entry].order = ++entriesEver;
			return entry;
		}

		void RemoveHook(List* list, std::uint32_t entry)
		{
			if (watcher.removed)
				watcher.removed(list, entry);
			auto& state = *active;
			if (list->index)
			{
				if (auto* index = IndexOf(state, list))
				{
					index->Remove(*list, static_cast<std::uint16_t>(entry));
					if (list->count <= IndexUntil)
						Drop(state, list);
				}
			}
			state.remove(list, entry);
		}

		/// Before the DLL takes it off the list's own values
		void Lower(List* list, float by)
		{
			auto& state = *active;
			auto* index = list->index ? IndexOf(state, list) : nullptr;
			if (!index)
				return;
			if (std::isfinite(by))
				index->Lower(by);
			else
				Drop(state, list);
		}

		void StepHook(void* event, std::byte* environment)
		{
			auto* manager = Read<std::byte*>(environment, EnvironmentTimeManager);
			Lower(Read<List*>(manager, TimeManagerList), static_cast<float>(Read<double>(environment, active->stepTime)));
			active->step(event, environment);
		}

		void ResetHullHook(std::byte* manager)
		{
			Lower(reinterpret_cast<List*>(manager + HullManagerList), Read<float>(manager, HullManagerValue));
			active->resetHull(manager);
		}

#if !defined(_WIN32)
		void ResetTimeHook(std::byte* manager, double time)
		{
			Lower(Read<List*>(manager, TimeManagerList), static_cast<float>(time - Read<double>(manager, TimeManagerBase)));
			active->resetTime(manager, time);
		}
#endif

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

	void event_list::Watch(const Watcher& told)
	{
		watcher = told;
	}

	const EventListSites* EventListPatch::Applied()
	{
		return active ? &active->sites : nullptr;
	}

	EventListCounts EventListPatch::Counts()
	{
		return active ? active->counts : EventListCounts{};
	}

	std::expected<EventListSites, std::string> EventListSites::Locate(const ModuleImage& image)
	{
		EventListSites found;
		for (auto [site, address] : {
				 std::pair{&sites::EventListConstruct, &found.construct},
				 {&sites::EventListAdd, &found.add},
				 {&sites::EventListRemove, &found.remove},
				 {&sites::EventListStep, &found.step},
				 {&sites::EventListResetHull, &found.resetHull},
#if !defined(_WIN32)
				 {&sites::EventListResetTime, &found.resetTime},
#endif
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
		auto stepTime = sites::EventListStepTime.Get();
		if (!stepTime)
			return std::unexpected(stepTime.error());
		auto& state = Installed();
		state.emplace();
		state->stepTime = *stepTime;
		state->sites = *found;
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
				 hook(found->step, Replacement<&StepHook>(), state->step),
				 hook(found->resetHull, Replacement<&ResetHullHook>(), state->resetHull),
#if !defined(_WIN32)
				 hook(found->resetTime, Replacement<&ResetTimeHook>(), state->resetTime),
#endif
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
