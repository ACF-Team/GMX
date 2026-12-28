#pragma once

#include "gmx/vphysics/event_list.h"

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

// The values of a sorted list side by side, to find a place in it without walking it. The list keeps 24 bytes an entry,
// anywhere in its array. Short lists have them by entry number, long ones in order, in blocks

namespace gmx::vphysics
{
	class EventListIndex
	{
	public:
		static constexpr std::uint16_t None = event_list::None;
		/// Nothing is before or after a NaN, and infinity stands for no entry
		static bool Takes(float value) { return value < 1.0e30f; }

		/// False, with nothing in it, when the list has a value it doesn't take or isn't in order.
		/// Once a NaN has been in it, it may never be again
		bool Fill(const event_list::List& list);
		void Clear();
		/// Whether it can take every entry the list has room for
		bool HasRoom(const event_list::List& list) const { return long_ || list.capacity <= ShortSlots; }

		struct Place
		{
			std::uint16_t next;
			std::uint16_t previous;
		};
		/// Puts it in front of every entry that isn't less. The list doesn't have to have it yet
		Place Insert(const event_list::List& list, std::uint16_t entry, float value);
		/// In front of everything
		void InsertFirst(std::uint16_t entry, float value);
		/// While the list still has it
		void Remove(const event_list::List& list, std::uint16_t entry);
		/// Every value is this much less
		void Lower(float by);
		/// The value of an entry it knows to be the first
		float First(std::uint16_t entry) const { return long_ ? sorted_->starts[0] : values_[entry]; }

	private:
		/// A list doubles its room when it's full. From 4 it gets to 639, from 16 to 543
		static constexpr int ShortSlots = 640;
		static constexpr int BlockSize = 128;

		struct Block
		{
			/// Eight at once are read from any of them
			alignas(32) std::array<float, BlockSize + 8> values;
			alignas(32) std::array<std::uint16_t, BlockSize> entries;
			int count = 0;
			int place = 0;
		};
		struct Sorted
		{
			std::vector<std::unique_ptr<Block>> blocks;
			/// Each block's first value
			std::vector<float> starts;
			/// Each entry's block
			std::vector<Block*> of;
			std::vector<std::unique_ptr<Block>> spare;

			std::unique_ptr<Block> NewBlock();
			void Append(std::uint16_t entry, float value);
			Place Insert(std::uint16_t entry, float value);
			void Remove(std::uint16_t entry);
			void Clear();
			void Know(std::uint16_t entry, Block* block);
			void Renumber(std::size_t from);
			static int Before(const Block& block, float value);
		};

		std::uint16_t Search(const event_list::List& list, float value) const;
		void Set(std::uint16_t entry, float value);

		/// NaN for entries that aren't in the list. Up to used_, 16 at a time
		alignas(32) std::array<float, ShortSlots> values_;
		int used_ = 0;
		std::uint16_t last_ = None;
		bool long_ = false;
		std::unique_ptr<Sorted> sorted_;
	};
}
