#pragma once

#include <cstddef>
#include <cstdint>

// IVP_U_Min_List, the sorted list IVP keeps its time events and what each object has to check next in

namespace gmx::vphysics::event_list
{
	/// No entry
	inline constexpr std::uint16_t None = 0xFFFF;

	struct Entry
	{
		std::uint16_t shortcutNext;
		std::uint16_t shortcutPrevious;
		/// While it's free, the next free one
		std::uint16_t next;
		std::uint16_t previous;
		float value;
		/// Padding in IVP's. Counts up with every entry added, to any list, while the event list patch is there
		std::uint32_t order;
		void* element;
	};
	static_assert(sizeof(Entry) == 24 && offsetof(Entry, value) == 8 && offsetof(Entry, element) == 16);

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

	/// Told about every list while the event list patch is there
	struct Watcher
	{
		/// A new list, maybe where another was
		void (*constructed)(List* list) = nullptr;
		/// Before the entry goes
		void (*removed)(List* list, std::uint32_t entry) = nullptr;
	};
	void Watch(const Watcher& watcher);
}
