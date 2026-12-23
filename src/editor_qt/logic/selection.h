#pragma once

#include "editor/id.h"

#include <bit>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <utility>
#include <vector>

namespace gmx::editor
{
	/// Ids side by side in one array, for millions of them
	class IdSet
	{
	public:
		class Iterator
		{
		public:
			using value_type = Id;
			using difference_type = std::ptrdiff_t;

			Iterator() = default;
			Iterator(const Id* at, const Id* end) : at_(at), end_(end) { Skip(); }

			Id operator*() const { return *at_; }
			Iterator& operator++()
			{
				++at_;
				Skip();
				return *this;
			}
			Iterator operator++(int)
			{
				auto was = *this;
				++*this;
				return was;
			}
			bool operator==(const Iterator& other) const { return at_ == other.at_; }

		private:
			void Skip()
			{
				while (at_ != end_ && !*at_)
					++at_;
			}

			const Id* at_ = nullptr;
			const Id* end_ = nullptr;
		};

		std::size_t size() const { return size_; }
		bool empty() const { return size_ == 0; }
		Iterator begin() const { return {slots_.data(), slots_.data() + slots_.size()}; }
		Iterator end() const { return {slots_.data() + slots_.size(), slots_.data() + slots_.size()}; }

		bool contains(Id id) const { return id && !slots_.empty() && slots_[PlaceOf(id)] == id; }

		void reserve(std::size_t count)
		{
			if (const auto slots = std::bit_ceil(count + count / 2 + 8); slots > slots_.size())
				Resize(slots);
		}

		/// None is never one of them
		bool insert(Id id)
		{
			if (!id)
				return false;
			reserve(size_ + 1);
			auto& slot = slots_[PlaceOf(id)];
			if (slot)
				return false;
			slot = id;
			++size_;
			return true;
		}

		bool erase(Id id)
		{
			if (!contains(id))
				return false;
			const auto mask = slots_.size() - 1;
			auto gap = PlaceOf(id);
			// the ones after it move up where they can still be found
			for (auto at = (gap + 1) & mask; slots_[at]; at = (at + 1) & mask)
			{
				if (((at - First(slots_[at])) & mask) >= ((at - gap) & mask))
				{
					slots_[gap] = slots_[at];
					gap = at;
				}
			}
			slots_[gap] = {};
			--size_;
			if (slots_.size() > 1024 && size_ < slots_.size() / 16)
				Resize(slots_.size() / 4);
			return true;
		}

		void clear()
		{
			slots_ = {};
			size_ = 0;
		}

	private:
		std::size_t First(Id id) const { return static_cast<std::size_t>((id.value * 0x9e3779b97f4a7c15u) >> (64 - std::countr_zero(slots_.size()))); }

		std::size_t PlaceOf(Id id) const
		{
			auto at = First(id);
			while (slots_[at] && slots_[at] != id)
				at = (at + 1) & (slots_.size() - 1);
			return at;
		}

		void Resize(std::size_t slots)
		{
			const auto was = std::exchange(slots_, std::vector<Id>(slots));
			for (auto id : was)
			{
				if (id)
					slots_[PlaceOf(id)] = id;
			}
		}

		/// None where there's nothing. A power of two of them
		std::vector<Id> slots_;
		std::size_t size_ = 0;
	};

	/// The selected objects. The active one is the last that was clicked, and one of them whenever there are any
	class Selection
	{
	public:
		bool Has(Id id) const { return ids_.contains(id); }
		Id Active() const { return active_; }
		std::size_t Size() const { return ids_.size(); }
		bool Empty() const { return ids_.empty(); }
		const IdSet& Ids() const { return ids_; }
		/// Another number after each change, never one another selection had. A copy has the same
		std::uint64_t Version() const { return version_; }

		void Clear() { Set({}); }
		void Only(Id id)
		{
			ids_.clear();
			Add(id);
		}
		void Add(Id id)
		{
			ids_.insert(id);
			active_ = id;
			Changed();
		}
		void Remove(Id id)
		{
			ids_.erase(id);
			Changed();
		}
		void Set(IdSet ids)
		{
			ids_ = std::move(ids);
			Changed();
		}

	private:
		void Changed()
		{
			version_ = ++versions_;
			if (!Has(active_))
				active_ = Empty() ? Id{} : *ids_.begin();
		}

		IdSet ids_;
		Id active_;
		std::uint64_t version_ = 0;
		static inline std::uint64_t versions_ = 0;
	};
}
