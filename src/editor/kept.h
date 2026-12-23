#pragma once

#include <memory>
#include <mutex>
#include <unordered_map>
#include <utility>

namespace gmx::editor
{
	/// Things worked out from data that never changes, each kept for as long as its data is
	template <class Data, class Value>
	class Kept
	{
	public:
		using DataPtr = std::shared_ptr<const Data>;
		using ValuePtr = std::shared_ptr<const Value>;

		/// Null for none yet
		ValuePtr Find(const DataPtr& data)
		{
			std::scoped_lock lock(mutex_);
			auto place = values_.find(data.get());
			// another's in the same place in memory may have been here before
			return place != values_.end() && place->second.data.lock() == data ? place->second.value : nullptr;
		}

		ValuePtr Put(const DataPtr& data, Value value)
		{
			auto made = std::make_shared<const Value>(std::move(value));
			std::scoped_lock lock(mutex_);
			if (values_.size() >= sweep_)
			{
				std::erase_if(values_, [](const auto& kept) { return kept.second.data.expired(); });
				sweep_ = 2 * values_.size() + 64;
			}
			values_.insert_or_assign(data.get(), Entry{data, made});
			return made;
		}

		/// make() gives the value the first time. Two threads at once may both make it
		template <class Fn>
		ValuePtr Of(const DataPtr& data, Fn&& make)
		{
			auto found = Find(data);
			return found ? found : Put(data, make());
		}

	private:
		struct Entry
		{
			std::weak_ptr<const Data> data;
			ValuePtr value;
		};

		std::mutex mutex_;
		std::unordered_map<const Data*, Entry> values_;
		std::size_t sweep_ = 64;
	};
}
