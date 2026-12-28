#include "gmx/vphysics/event_list_index.h"

#include <algorithm>
#include <utility>

namespace gmx::vphysics
{
	void EventListIndex::Clear()
	{
		order_.clear();
		blocks_.clear();
		size_ = 0;
	}

	int EventListIndex::Within(const Block& block, std::uint16_t entry)
	{
		auto begin = block.entries.begin();
		return static_cast<int>(std::find(begin, begin + block.count, entry) - begin);
	}

	void EventListIndex::Renumber(std::size_t from)
	{
		for (; from < order_.size(); ++from)
			order_[from]->place = static_cast<int>(from);
	}

	std::uint16_t EventListIndex::Before(std::uint16_t entry) const
	{
		const Block* block = BlockOf(entry);
		if (!block)
			return None;
		int at = Within(*block, entry);
		if (at > 0)
			return block->entries[static_cast<std::size_t>(at) - 1];
		if (block->place == 0)
			return None;
		const Block& front = *order_[static_cast<std::size_t>(block->place) - 1];
		return front.entries[static_cast<std::size_t>(front.count) - 1];
	}

	bool EventListIndex::Insert(std::uint16_t entry, std::uint16_t next)
	{
		Block* block = nullptr;
		int at = 0;
		if (next != None)
		{
			block = BlockOf(next);
			if (!block)
				return false;
			at = Within(*block, next);
		}
		else if (!order_.empty())
		{
			block = order_.back().get();
			at = block->count;
		}
		else
		{
			block = order_.emplace_back(std::make_unique<Block>()).get();
		}

		if (block->count == BlockSize)
		{
			constexpr int Half = BlockSize / 2;
			auto second = std::make_unique<Block>();
			second->count = BlockSize - Half;
			std::copy(block->entries.begin() + Half, block->entries.end(), second->entries.begin());
			block->count = Half;
			for (int i = 0; i < second->count; ++i)
				blocks_[second->entries[static_cast<std::size_t>(i)]] = second.get();
			auto place = static_cast<std::size_t>(block->place) + 1;
			Block* half = second.get();
			order_.insert(order_.begin() + static_cast<std::ptrdiff_t>(place), std::move(second));
			Renumber(place);
			if (at > Half)
			{
				block = half;
				at -= Half;
			}
		}

		auto begin = block->entries.begin();
		std::copy_backward(begin + at, begin + block->count, begin + block->count + 1);
		block->entries[static_cast<std::size_t>(at)] = entry;
		++block->count;
		if (entry >= blocks_.size())
			blocks_.resize(std::max<std::size_t>(static_cast<std::size_t>(entry) + 1, blocks_.size() * 2));
		blocks_[entry] = block;
		++size_;
		return true;
	}

	bool EventListIndex::Remove(std::uint16_t entry)
	{
		Block* block = BlockOf(entry);
		if (!block)
			return false;
		auto begin = block->entries.begin();
		int at = Within(*block, entry);
		std::copy(begin + at + 1, begin + block->count, begin + at);
		--block->count;
		blocks_[entry] = nullptr;
		--size_;
		if (block->count == 0)
		{
			auto place = static_cast<std::size_t>(block->place);
			order_.erase(order_.begin() + static_cast<std::ptrdiff_t>(place));
			Renumber(place);
		}
		return true;
	}
}
