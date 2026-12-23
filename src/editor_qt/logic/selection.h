#pragma once

#include "editor/id.h"

#include <unordered_set>

namespace gmx::editor
{
	/// The selected objects. The active one is the last that was clicked, and may be none of them
	class Selection
	{
	public:
		bool Has(Id id) const { return ids_.contains(id); }
		Id Active() const { return active_; }
		std::size_t Size() const { return ids_.size(); }
		bool Empty() const { return ids_.empty(); }
		const std::unordered_set<Id>& Ids() const { return ids_; }

		void Clear()
		{
			ids_.clear();
			active_ = {};
		}
		void Only(Id id)
		{
			ids_.clear();
			Add(id);
		}
		void Add(Id id)
		{
			if (id)
				ids_.insert(id);
			active_ = id;
		}
		void Remove(Id id)
		{
			ids_.erase(id);
			if (active_ == id)
				active_ = {};
		}
		void Set(std::unordered_set<Id> ids)
		{
			ids_ = std::move(ids);
			if (!ids_.contains(active_))
				active_ = {};
		}

	private:
		std::unordered_set<Id> ids_;
		Id active_;
	};
}
