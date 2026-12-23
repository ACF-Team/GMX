#pragma once

#include "editor/object.h"

#include <array>
#include <cstddef>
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

		std::size_t Size() const { return size_; }
		const Bucket& At(std::size_t bucket) const;
		/// Whether both have the very same bucket
		bool Shares(const Table& other, std::size_t bucket) const { return buckets_[bucket] == other.buckets_[bucket]; }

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

		std::array<std::shared_ptr<Bucket>, BucketCount> buckets_;
		std::size_t size_ = 0;
	};
}
