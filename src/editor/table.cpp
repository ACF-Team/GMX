#include "editor/table.h"

#include <algorithm>
#include <atomic>

namespace gmx::editor
{
	namespace
	{
		template <class Bucket>
		auto PlaceOf(Bucket& bucket, Id id)
		{
			return std::ranges::lower_bound(bucket, id, {}, [](const ObjectPtr& object) { return object->id; });
		}
	}

	Table::Table(std::vector<Bucket> buckets)
	{
		for (std::size_t i = 0; i < buckets.size(); ++i)
		{
			if (buckets[i].empty())
				continue;
			size_ += buckets[i].size();
			buckets_[i] = std::make_shared<Bucket>(std::move(buckets[i]));
		}
	}

	const Table::Bucket& Table::At(std::size_t bucket) const
	{
		static const Bucket none;
		return buckets_[bucket] ? *buckets_[bucket] : none;
	}

	Table::Bucket& Table::Own(std::size_t index)
	{
		auto& bucket = buckets_[index];
		if (!bucket)
			bucket = std::make_shared<Bucket>();
		else if (bucket.use_count() > 1)
			bucket = std::make_shared<Bucket>(*bucket);
		else
			// a copy another thread just let go of
			std::atomic_thread_fence(std::memory_order_acquire);
		return *bucket;
	}

	const ObjectPtr& Table::Find(Id id) const
	{
		static const ObjectPtr none;
		const auto& bucket = At(BucketOf(id));
		auto place = PlaceOf(bucket, id);
		return place != bucket.end() && (*place)->id == id ? *place : none;
	}

	ObjectPtr Table::Swap(ObjectPtr object)
	{
		auto& bucket = Own(BucketOf(object->id));
		auto place = PlaceOf(bucket, object->id);
		if (place != bucket.end() && (*place)->id == object->id)
		{
			std::swap(*place, object);
			return object;
		}
		bucket.insert(place, std::move(object));
		return nullptr;
	}

	ObjectPtr Table::Drop(Id id)
	{
		if (!Find(id))
			return nullptr;
		auto& bucket = Own(BucketOf(id));
		auto place = PlaceOf(bucket, id);
		auto object = std::move(*place);
		bucket.erase(place);
		return object;
	}

	ObjectPtr Table::Put(ObjectPtr object)
	{
		auto was = Swap(std::move(object));
		size_ += !was;
		return was;
	}

	ObjectPtr Table::Take(Id id)
	{
		auto was = Drop(id);
		size_ -= was != nullptr;
		return was;
	}
}
