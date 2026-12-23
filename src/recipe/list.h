#pragma once

#include "recipe/budget.h"

#include <cstdint>
#include <map>
#include <memory>
#include <utility>
#include <vector>

namespace gmx::recipe
{
	/// Records of doubles one after another. Lua reads and writes it through FFI (lua/core.lua), so its layout is there too
	struct List
	{
		double* data = nullptr;
		std::uint32_t count = 0;
		std::uint32_t room = 0;
		/// Doubles a record
		std::uint32_t stride = 0;
		std::uint32_t pad = 0;

		double* At(std::uint32_t i) const { return data + static_cast<std::size_t>(stride) * i; }
	};

	/// A run's lists and their memory. Big ones grow where they are.
	/// <b>NOTE:</b> Memory is only let go with the run. A recipe can hold on to a record of a list that has grown or gone since,
	/// so what a list leaves is only for other lists: all of it is numbers, and steps check those each time
	class Lists
	{
	public:
		explicit Lists(Budget& budget) : budget_(budget) {}
		~Lists();
		Lists(const Lists&) = delete;
		Lists& operator=(const Lists&) = delete;

		/// Null when there are too many
		List* Make(std::uint32_t stride);
		/// False when there's no memory for it
		bool Need(List& list, std::uint64_t count);
		/// A list no script has any more
		void Drop(List& list);
		/// A new last record, null without memory
		double* Add(List& list);

	private:
		struct Held : List
		{
			/// A big one's addresses, and how many bytes of them have memory
			std::uint8_t* start = nullptr;
			std::size_t held = 0;
			/// What it had while it was small, with their bytes
			std::vector<std::pair<double*, std::size_t>> blocks;
		};

		/// One that's left of that size, or a new one
		double* BlockOf(std::size_t bytes);
		double* NewBlock(std::size_t bytes);

		Budget& budget_;
		std::vector<std::unique_ptr<Held>> lists_;
		/// Those dropped, for Make
		std::vector<Held*> gone_;
		std::vector<void*> blocks_;
		std::vector<std::pair<void*, std::size_t>> reserved_;
		/// What big ones have left: addresses and how much of them has memory
		std::vector<std::pair<std::uint8_t*, std::size_t>> left_;
		/// And small ones, by their bytes
		std::map<std::size_t, std::vector<double*>> leftBlocks_;
	};
}
