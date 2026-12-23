#pragma once

#include "editor/object.h"
#include "editor/runs.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace gmx::editor
{
	/// A map's objects by id. A copy shares everything until one of the two changes, so another thread can draw or save
	/// one while the map is edited
	class Table
	{
	public:
		/// By an id's top bits
		static constexpr std::size_t BucketBits = 12;
		static constexpr std::size_t BucketCount = std::size_t(1) << BucketBits;
		/// In order of their ids
		using Bucket = std::vector<ObjectPtr>;

		Table() = default;
		/// BucketCount of them, each with its own objects in order
		explicit Table(std::vector<Bucket> buckets);

		static constexpr std::size_t BucketOf(Id id) { return static_cast<std::size_t>(id.value >> (64 - BucketBits)); }

		/// Null for none
		const ObjectPtr& Find(Id id) const;
		/// In place of the one with its id. Gives back that one, or null
		ObjectPtr Put(ObjectPtr object);
		ObjectPtr Take(Id id);
		/// Many at once, on every core: object(i) in place of the one with id(i), or null for none. Each id once
		template <class IdOf, class ObjectOf>
		void Change(std::size_t count, IdOf&& id, ObjectOf&& object)
		{
			std::vector<std::uint32_t> starts(BucketCount + 1), order(count);
			for (std::size_t i = 0; i < count; ++i)
				++starts[BucketOf(id(i)) + 1];
			for (std::size_t b = 0; b < BucketCount; ++b)
				starts[b + 1] += starts[b];
			auto next = starts;
			for (std::size_t i = 0; i < count; ++i)
				order[next[BucketOf(id(i))]++] = static_cast<std::uint32_t>(i);
			std::atomic<std::ptrdiff_t> more = 0;
			gmx::editor::ForEach(BucketCount, 64, count < 4096 ? Threads::One : Threads::All, [&](std::size_t b) {
				std::ptrdiff_t own = 0;
				for (auto i = starts[b]; i < starts[b + 1]; ++i)
				{
					const ObjectPtr& to = object(order[i]);
					const bool was = to ? Swap(to) != nullptr : Drop(id(order[i])) != nullptr;
					own += static_cast<int>(to != nullptr) - static_cast<int>(was);
				}
				more += own;
			});
			size_ += static_cast<std::size_t>(more.load());
		}

		std::size_t Size() const { return size_; }
		const Bucket& At(std::size_t bucket) const;
		/// Whether both have the very same bucket
		bool Shares(const Table& other, std::size_t bucket) const { return buckets_[bucket] == other.buckets_[bucket]; }
		/// Or one with the very same objects, as undo makes
		bool Same(const Table& other, std::size_t bucket) const { return Shares(other, bucket) || At(bucket) == other.At(bucket); }

		template <class Fn>
		void ForEach(Fn&& fn) const
		{
			for (const auto& bucket : buckets_)
			{
				if (!bucket)
					continue;
				for (const auto& object : *bucket)
					fn(object);
			}
		}

	private:
		Bucket& Own(std::size_t bucket);
		// without counting
		ObjectPtr Swap(ObjectPtr object);
		ObjectPtr Drop(Id id);

		std::array<std::shared_ptr<Bucket>, BucketCount> buckets_;
		std::size_t size_ = 0;
	};
}
