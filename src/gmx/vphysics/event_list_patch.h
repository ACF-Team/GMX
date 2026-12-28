#pragma once

#include "gmx/patching/patch.h"

#include <cstdint>
#include <expected>
#include <string>

// IVP keeps what each object has to check next in a sorted list, IVP_U_Min_List, and its time events in another. Adding
// to one walks it, which is most of the time props of many pieces take.
// Lists get an index (event_list_index.h). Every entry ends up in the same place, with the same number, as without.
// Only a list with a NaN in it can come out in another order

namespace gmx::vphysics
{
	struct EventListSites
	{
		/// IVP_U_Min_List's constructor, add and remove_minlist_elem
		std::uintptr_t construct = 0;
		std::uintptr_t add = 0;
		std::uintptr_t remove = 0;
		/// What takes the same off every value of a list
		std::uintptr_t step = 0;
		std::uintptr_t resetHull = 0;
		/// Not on Windows
		std::uintptr_t resetTime = 0;

		static std::expected<EventListSites, std::string> Locate(const ModuleImage& image);
	};

	struct EventListCounts
	{
		/// Entries an index found the place of
		long long placed = 0;
		/// Indexes that didn't have their list's first value. There shouldn't be any
		long long lost = 0;
	};

	class EventListPatch final : public Patch
	{
	public:
		std::string_view Name() const override { return "vphysics fast event lists"; }
		std::string_view Module() const override { return "vphysics.dll"; }
		std::expected<void, std::string> Apply(const ModuleImage& image) override;
		/// Where its functions are, null while it isn't there
		static const EventListSites* Applied();
		static EventListCounts Counts();
		/// Back to the DLL's own, for the tests. No list made while it was there may be left
		static void Remove();
	};
}
