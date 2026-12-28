#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

// The order of a sorted list's entries, in blocks, to find a place in it without walking it.
// It only knows the entries by their numbers. The values stay in the list, which can move them all by the same amount

namespace gmx::vphysics
{
	class EventListIndex
	{
	public:
		static constexpr std::uint16_t None = 0xFFFF;

		void Clear();
		int Size() const { return size_; }

		/// The first entry that comes at or after a value, None for the end. before(entry): it comes before the value
		template <class Before>
		std::uint16_t Find(Before&& before) const
		{
			// the last block that starts before it
			std::size_t low = 0, high = order_.size();
			while (low < high)
			{
				std::size_t middle = (low + high) / 2;
				if (before(order_[middle]->entries[0]))
					low = middle + 1;
				else
					high = middle;
			}
			if (low == 0)
				return order_.empty() ? None : order_[0]->entries[0];
			const Block& block = *order_[low - 1];
			int first = 1, last = block.count;
			while (first < last)
			{
				int middle = (first + last) / 2;
				if (before(block.entries[static_cast<std::size_t>(middle)]))
					first = middle + 1;
				else
					last = middle;
			}
			if (first < block.count)
				return block.entries[static_cast<std::size_t>(first)];
			return low < order_.size() ? order_[low]->entries[0] : None;
		}

		/// The entry in front of one that's in here, None at the start
		std::uint16_t Before(std::uint16_t entry) const;

		/// next: the entry it goes before, None for the end. False when next isn't in here
		bool Insert(std::uint16_t entry, std::uint16_t next);
		/// False when it isn't in here
		bool Remove(std::uint16_t entry);

	private:
		static constexpr int BlockSize = 124;
		struct Block
		{
			int place = 0;
			int count = 0;
			std::array<std::uint16_t, BlockSize> entries;
		};

		Block* BlockOf(std::uint16_t entry) const { return entry < blocks_.size() ? blocks_[entry] : nullptr; }
		static int Within(const Block& block, std::uint16_t entry);
		void Renumber(std::size_t from);

		std::vector<std::unique_ptr<Block>> order_;
		/// Each entry's block
		std::vector<Block*> blocks_;
		int size_ = 0;
	};
}
