#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace gmx::mirror
{
	/// Values by pointer, for tables that are asked thousands of times a tick. The values are in one array, the slots in
	/// another, and a slot is found within a few steps of where its pointer hashes to.
	/// References last until something is added or erased. This is NOT thread safe
	template <class Value>
	class PointerMap
	{
	public:
		Value* Find(const void* key)
		{
			auto* slot = SlotOf(key);
			return slot ? &entries_[slot->entry].second : nullptr;
		}
		const Value* Find(const void* key) const { return const_cast<PointerMap*>(this)->Find(key); }

		/// Made if it isn't there. Not for null
		Value& operator[](const void* key)
		{
			if (auto* found = Find(key))
				return *found;
			// at most half full
			if ((entries_.size() + 1) * 2 > slots_.size())
				Grow();
			Fill(key, static_cast<std::uint32_t>(entries_.size()));
			return entries_.emplace_back(key, Value{}).second;
		}

		bool Erase(const void* key)
		{
			auto* slot = SlotOf(key);
			if (!slot)
				return false;
			// the last one takes its place
			const auto entry = slot->entry;
			if (entry + 1 != entries_.size())
			{
				SlotOf(entries_.back().first)->entry = entry;
				entries_[entry] = std::move(entries_.back());
			}
			entries_.pop_back();

			// what was pushed on past the gap goes back
			auto gap = static_cast<std::size_t>(slot - slots_.data());
			for (auto at = Next(gap); slots_[at].key; at = Next(at))
			{
				if (((at - Home(slots_[at].key)) & Mask()) >= ((at - gap) & Mask()))
				{
					slots_[gap] = slots_[at];
					gap = at;
				}
			}
			slots_[gap] = {};
			return true;
		}

		void Clear()
		{
			slots_.clear();
			entries_.clear();
		}

		std::size_t Size() const { return entries_.size(); }

		auto begin() { return entries_.begin(); }
		auto end() { return entries_.end(); }

	private:
		struct Slot
		{
			const void* key = nullptr;
			std::uint32_t entry = 0;
		};

		std::size_t Mask() const { return slots_.size() - 1; }
		std::size_t Next(std::size_t at) const { return (at + 1) & Mask(); }
		std::size_t Home(const void* key) const
		{
			const auto hash = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(key)) * 0x9E3779B97F4A7C15ull;
			return static_cast<std::size_t>(hash >> (64 - std::countr_zero(slots_.size())));
		}

		Slot* SlotOf(const void* key)
		{
			if (!key || slots_.empty())
				return nullptr;
			for (auto at = Home(key); slots_[at].key; at = Next(at))
			{
				if (slots_[at].key == key)
					return &slots_[at];
			}
			return nullptr;
		}

		void Fill(const void* key, std::uint32_t entry)
		{
			auto at = Home(key);
			while (slots_[at].key)
				at = Next(at);
			slots_[at] = {key, entry};
		}

		void Grow()
		{
			const auto size = slots_.empty() ? std::size_t{16} : slots_.size() * 2;
			slots_.assign(size, {});
			for (std::uint32_t entry = 0; entry < entries_.size(); ++entry)
				Fill(entries_[entry].first, entry);
		}

		std::vector<Slot> slots_;
		std::vector<std::pair<const void*, Value>> entries_;
	};
}
