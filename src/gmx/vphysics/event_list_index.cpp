#include "gmx/vphysics/event_list_index.h"

#include <algorithm>
#include <bit>
#include <immintrin.h>
#include <limits>
#include <utility>

namespace gmx::vphysics
{
	namespace
	{
		constexpr float Nothing = std::numeric_limits<float>::quiet_NaN();
		constexpr float Infinity = std::numeric_limits<float>::infinity();

		inline float Least(__m256 values)
		{
			__m128 least = _mm_min_ps(_mm256_castps256_ps128(values), _mm256_extractf128_ps(values, 1));
			least = _mm_min_ps(least, _mm_movehl_ps(least, least));
			return _mm_cvtss_f32(_mm_min_ss(least, _mm_shuffle_ps(least, least, 1)));
		}
	}

	bool EventListIndex::Fill(const event_list::List& list)
	{
		Clear();
		long_ = list.capacity > ShortSlots;
		if (long_ && !sorted_)
			sorted_ = std::make_unique<Sorted>();
		float before = -Infinity;
		for (std::uint32_t at = list.first; at != None; at = list.entries[at].next)
		{
			const float value = list.entries[at].value;
			if (!Takes(value) || value < std::exchange(before, value))
			{
				Clear();
				return false;
			}
			const auto entry = static_cast<std::uint16_t>(at);
			if (long_)
			{
				sorted_->Append(entry, value);
				continue;
			}
			Set(entry, value);
			last_ = entry;
		}
		return true;
	}

	void EventListIndex::Clear()
	{
		used_ = 0;
		last_ = None;
		long_ = false;
		if (sorted_)
			sorted_->Clear();
	}

	void EventListIndex::Set(std::uint16_t entry, float value)
	{
		for (; used_ <= entry; used_ += 16)
			std::fill_n(values_.begin() + used_, 16, Nothing);
		values_[entry] = value;
	}

	std::uint16_t EventListIndex::Search(const event_list::List& list, float value) const
	{
		// the least of those that aren't less, and what's NaN never is
		const __m256 wanted = _mm256_set1_ps(value), infinity = _mm256_set1_ps(Infinity);
		const float* values = values_.data();
		auto least = [&](__m256 before, int at) {
			const __m256 eight = _mm256_load_ps(values + at);
			return _mm256_min_ps(_mm256_blendv_ps(infinity, eight, _mm256_cmp_ps(eight, wanted, _CMP_GE_OQ)), before);
		};
		__m256 even = infinity, odd = infinity;
		for (int at = 0; at < used_; at += 16)
		{
			even = least(even, at);
			odd = least(odd, at + 8);
		}
		const float next = Least(_mm256_min_ps(even, odd));
		if (next == Infinity)
			return None;

		const __m256 found = _mm256_set1_ps(next);
		std::uint32_t entry = 0;
		for (int at = 0; at < used_; at += 8)
		{
			if (auto same = static_cast<unsigned>(_mm256_movemask_ps(_mm256_cmp_ps(_mm256_load_ps(values + at), found, _CMP_EQ_OQ))))
			{
				entry = static_cast<std::uint32_t>(at + std::countr_zero(same));
				break;
			}
		}
		// it goes before all that are the same
		for (std::uint32_t before = list.entries[entry].previous; before != None && list.entries[before].value == next; before = list.entries[entry].previous)
			entry = before;
		return static_cast<std::uint16_t>(entry);
	}

	EventListIndex::Place EventListIndex::Insert(const event_list::List& list, std::uint16_t entry, float value)
	{
		if (long_)
			return sorted_->Insert(entry, value);
		const std::uint16_t next = Search(list, value);
		const Place place{next, next == None ? last_ : list.entries[next].previous};
		if (next == None)
			last_ = entry;
		Set(entry, value);
		return place;
	}

	void EventListIndex::InsertFirst(std::uint16_t entry, float value)
	{
		if (long_)
		{
			sorted_->Insert(entry, value);
			return;
		}
		if (last_ == None)
			last_ = entry;
		Set(entry, value);
	}

	void EventListIndex::Remove(const event_list::List& list, std::uint16_t entry)
	{
		if (long_)
		{
			sorted_->Remove(entry);
			return;
		}
		values_[entry] = Nothing;
		if (last_ == entry)
			last_ = list.entries[entry].previous;
	}

	void EventListIndex::Lower(float by)
	{
		const __m256 eight = _mm256_set1_ps(by);
		auto lower = [&](float* values, int count) {
			int at = 0;
			for (; at + 8 <= count; at += 8)
				_mm256_storeu_ps(values + at, _mm256_sub_ps(_mm256_loadu_ps(values + at), eight));
			for (; at < count; ++at)
				values[at] = values[at] - by;
		};
		if (!long_)
		{
			lower(values_.data(), used_);
			return;
		}
		for (auto& block : sorted_->blocks)
			lower(block->values.data(), block->count);
		lower(sorted_->starts.data(), static_cast<int>(sorted_->starts.size()));
	}

	std::unique_ptr<EventListIndex::Block> EventListIndex::Sorted::NewBlock()
	{
		if (spare.empty())
			return std::make_unique<Block>();
		auto block = std::move(spare.back());
		spare.pop_back();
		block->count = 0;
		return block;
	}

	void EventListIndex::Sorted::Clear()
	{
		for (auto& block : blocks)
			spare.push_back(std::move(block));
		blocks.clear();
		starts.clear();
	}

	void EventListIndex::Sorted::Know(std::uint16_t entry, Block* block)
	{
		if (entry >= of.size())
			of.resize(std::max<std::size_t>(static_cast<std::size_t>(entry) + 1, of.size() * 2));
		of[entry] = block;
	}

	void EventListIndex::Sorted::Renumber(std::size_t from)
	{
		for (; from < blocks.size(); ++from)
			blocks[from]->place = static_cast<int>(from);
	}

	void EventListIndex::Sorted::Append(std::uint16_t entry, float value)
	{
		// some room for what comes between them
		if (blocks.empty() || blocks.back()->count >= BlockSize * 3 / 4)
		{
			blocks.push_back(NewBlock());
			blocks.back()->place = static_cast<int>(blocks.size()) - 1;
			starts.push_back(value);
		}
		auto& block = *blocks.back();
		block.values[static_cast<std::size_t>(block.count)] = value;
		block.entries[static_cast<std::size_t>(block.count)] = entry;
		++block.count;
		Know(entry, &block);
	}

	/// How many of its values are less
	int EventListIndex::Sorted::Before(const Block& block, float value)
	{
		int low = 0, high = block.count;
		while (high - low > 16)
		{
			const int middle = (low + high) / 2;
			if (block.values[static_cast<std::size_t>(middle)] < value)
				low = middle + 1;
			else
				high = middle;
		}
		const __m256 wanted = _mm256_set1_ps(value);
		int before = low;
		for (int at = low; at < high; at += 8)
		{
			auto less = static_cast<unsigned>(_mm256_movemask_ps(_mm256_cmp_ps(_mm256_loadu_ps(block.values.data() + at), wanted, _CMP_LT_OQ)));
			if (high - at < 8)
				less &= (1u << (high - at)) - 1;
			before += std::popcount(less);
		}
		return before;
	}

	EventListIndex::Place EventListIndex::Sorted::Insert(std::uint16_t entry, float value)
	{
		if (blocks.empty())
		{
			Append(entry, value);
			return {None, None};
		}
		// the last block that starts before it
		const auto after = static_cast<std::size_t>(std::ranges::lower_bound(starts, value) - starts.begin());
		Block* block = blocks[after ? after - 1 : 0].get();
		int at = after ? Before(*block, value) : 0;
		if (block->count == BlockSize)
		{
			constexpr int Half = BlockSize / 2;
			auto second = NewBlock();
			std::copy(block->values.begin() + Half, block->values.begin() + BlockSize, second->values.begin());
			std::copy(block->entries.begin() + Half, block->entries.end(), second->entries.begin());
			second->count = BlockSize - Half;
			block->count = Half;
			for (int i = 0; i < second->count; ++i)
				of[second->entries[static_cast<std::size_t>(i)]] = second.get();
			Block* half = second.get();
			const auto place = block->place + 1;
			starts.insert(starts.begin() + place, half->values[0]);
			blocks.insert(blocks.begin() + place, std::move(second));
			Renumber(static_cast<std::size_t>(place));
			if (at > Half)
			{
				block = half;
				at -= Half;
			}
		}

		const auto place = static_cast<std::size_t>(block->place);
		Place found{None, None};
		if (at < block->count)
			found.next = block->entries[static_cast<std::size_t>(at)];
		else if (place + 1 < blocks.size())
			found.next = blocks[place + 1]->entries[0];
		if (at > 0)
			found.previous = block->entries[static_cast<std::size_t>(at) - 1];
		else if (place > 0)
			found.previous = blocks[place - 1]->entries[static_cast<std::size_t>(blocks[place - 1]->count) - 1];

		auto values = block->values.begin();
		auto entries = block->entries.begin();
		std::copy_backward(values + at, values + block->count, values + block->count + 1);
		std::copy_backward(entries + at, entries + block->count, entries + block->count + 1);
		values[at] = value;
		entries[at] = entry;
		++block->count;
		if (at == 0)
			starts[place] = value;
		Know(entry, block);
		return found;
	}

	void EventListIndex::Sorted::Remove(std::uint16_t entry)
	{
		Block* block = of[entry];
		auto values = block->values.begin();
		auto entries = block->entries.begin();
		const __m256i wanted = _mm256_set1_epi16(static_cast<short>(entry));
		int at = 0;
		for (;; at += 16)
		{
			// two bits each
			if (auto same = static_cast<unsigned>(_mm256_movemask_epi8(_mm256_cmpeq_epi16(_mm256_load_si256(reinterpret_cast<const __m256i*>(block->entries.data() + at)), wanted))))
			{
				at += std::countr_zero(same) / 2;
				break;
			}
		}
		std::copy(values + at + 1, values + block->count, values + at);
		std::copy(entries + at + 1, entries + block->count, entries + at);
		--block->count;
		const auto place = static_cast<std::size_t>(block->place);
		if (block->count == 0)
		{
			spare.push_back(std::move(blocks[place]));
			blocks.erase(blocks.begin() + block->place);
			starts.erase(starts.begin() + block->place);
			Renumber(place);
		}
		else if (at == 0)
		{
			starts[place] = values[0];
		}
	}
}
