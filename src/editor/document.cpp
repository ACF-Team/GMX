#include "editor/document.h"

namespace gmx::editor
{
	std::size_t Document::Draft::PlaceOf(Id id)
	{
		auto [place, made] = places_.try_emplace(id, changes_.size());
		if (made)
		{
			const auto& object = objects_.Find(id);
			changes_.push_back({object, object});
		}
		return place->second;
	}

	const ObjectPtr& Document::Draft::Find(Id id) const
	{
		auto place = places_.find(id);
		return place != places_.end() ? changes_[place->second].after : objects_.Find(id);
	}

	void Document::Draft::Put(Object object)
	{
		if (!object.id)
			object.id = Id::New();
		auto place = PlaceOf(object.id);
		changes_[place].after = std::make_shared<const Object>(std::move(object));
	}

	void Document::Draft::Remove(Id id)
	{
		if (Find(id))
			changes_[PlaceOf(id)].after = nullptr;
	}

	bool Document::Finish(Draft& draft, Edit& edit)
	{
		// made and removed again, or never touched
		std::erase_if(draft.changes_, [](const Change& change) { return change.before == change.after; });
		edit.changes = std::move(draft.changes_);
		return !edit.changes.empty();
	}

	void Document::Apply(const Edit& edit)
	{
		for (const auto& change : edit.changes)
		{
			if (change.after)
				objects_.Put(change.after);
			else
				objects_.Take(change.before->id);
		}
		for (const auto& watcher : watchers_)
			watcher(edit);
	}

	Edit Document::Backwards(const Edit& edit)
	{
		Edit back{edit.name, {}};
		back.changes.reserve(edit.changes.size());
		for (const auto& change : edit.changes)
			back.changes.push_back({change.after, change.before});
		return back;
	}

	bool Document::Do(std::string_view name, const Fn& fn)
	{
		Draft draft(objects_);
		fn(draft);
		Step step{{std::string(name), {}}};
		if (!Finish(draft, step.edit))
			return false;
		for (const auto& change : step.edit.changes)
		{
			// what undo alone keeps alive
			if (change.before)
				step.bytes += Cost(*change.before, change.after.get());
			step.bytes += sizeof(change);
		}
		undone_.clear();
		step.state = ++states_;
		bytes_ += step.bytes;
		done_.push_back(std::move(step));
		Apply(done_.back().edit);
		Forget();
		return true;
	}

	bool Document::Again(const Fn& fn)
	{
		if (done_.empty())
			return false;
		auto name = done_.back().edit.name;
		Undo();
		return Do(name, fn);
	}

	bool Document::Undo()
	{
		if (done_.empty())
			return false;
		undone_.push_back(std::move(done_.back()));
		done_.pop_back();
		bytes_ -= undone_.back().bytes;
		Apply(Backwards(undone_.back().edit));
		return true;
	}

	bool Document::Redo()
	{
		if (undone_.empty())
			return false;
		done_.push_back(std::move(undone_.back()));
		undone_.pop_back();
		bytes_ += done_.back().bytes;
		Apply(done_.back().edit);
		return true;
	}

	void Document::SetUndoLimit(std::size_t bytes)
	{
		limit_ = bytes;
		Forget();
	}

	void Document::Forget()
	{
		while (bytes_ > limit_ && done_.size() > 1)
		{
			bytes_ -= done_.front().bytes;
			first_ = done_.front().state;
			done_.pop_front();
		}
	}
}
