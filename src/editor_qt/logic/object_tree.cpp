#include "editor_qt/logic/object_tree.h"

#include "editor/runs.h"
#include "editor_qt/logic/properties.h"

#include <algorithm>
#include <bit>
#include <ranges>
#include <thread>
#include <unordered_set>
#include <utility>

namespace gmx::editor
{
	namespace
	{
		constexpr std::size_t ManyObjects = 32768;

		char Lower(char c)
		{
			return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
		}

		bool IsDigit(char c)
		{
			return c >= '0' && c <= '9';
		}

		// crate2 before crate10
		int Compare(std::string_view a, std::string_view b)
		{
			std::size_t i = 0, j = 0;
			while (i < a.size() && j < b.size())
			{
				if (IsDigit(a[i]) && IsDigit(b[j]))
				{
					while (i < a.size() && a[i] == '0')
						++i;
					while (j < b.size() && b[j] == '0')
						++j;
					const auto startA = i, startB = j;
					while (i < a.size() && IsDigit(a[i]))
						++i;
					while (j < b.size() && IsDigit(b[j]))
						++j;
					if (i - startA != j - startB)
						return i - startA < j - startB ? -1 : 1;
					if (int order = a.substr(startA, i - startA).compare(b.substr(startB, j - startB)))
						return order;
					continue;
				}
				const auto x = static_cast<unsigned char>(Lower(a[i++])), y = static_cast<unsigned char>(Lower(b[j++]));
				if (x != y)
					return x < y ? -1 : 1;
			}
			const auto leftA = a.size() - i, leftB = b.size() - j;
			return leftA == leftB ? 0 : leftA < leftB ? -1 : 1;
		}

		// fn(first, end) on every core
		template <class Fn>
		void Parts(std::size_t count, Fn fn)
		{
			const std::size_t cores = count < ManyObjects ? 1 : std::clamp<std::size_t>(std::thread::hardware_concurrency(), 1, 16);
			std::vector<std::jthread> threads;
			for (std::size_t i = 1; i < cores; ++i)
				threads.emplace_back([=] { fn(count * i / cores, count * (i + 1) / cores); });
			fn(0, count / cores);
		}

		template <class T, class Less>
		void Sort(std::vector<T>& list, Less less)
		{
			if (list.size() < ManyObjects)
			{
				std::ranges::sort(list, less);
				return;
			}
			const std::size_t parts = std::bit_ceil(std::clamp<std::size_t>(std::thread::hardware_concurrency(), 1, 16));
			auto at = [&](std::size_t part) { return list.begin() + static_cast<std::ptrdiff_t>(list.size() * part / parts); };
			{
				std::vector<std::jthread> threads;
				for (std::size_t i = 0; i < parts; ++i)
					threads.emplace_back([=] { std::sort(at(i), at(i + 1), less); });
			}
			for (std::size_t width = 1; width < parts; width *= 2)
			{
				std::vector<std::jthread> threads;
				for (std::size_t i = 0; i < parts; i += width * 2)
					threads.emplace_back([=] { std::inplace_merge(at(i), at(i + width), at(i + width * 2), less); });
			}
		}
	}

	bool IsFolder(const Object& object)
	{
		return object.shape.index() == 0 && !object.entity;
	}

	bool IsTrigger(const Object& object)
	{
		return object.entity && object.entity->classname.Str().starts_with("trigger");
	}

	bool ObjectTree::Before(const Object& a, const Object& b)
	{
		const int order = Compare(a.name, b.name);
		return order != 0 ? order < 0 : a.id < b.id;
	}

	ObjectTree::ObjectTree(const Table& objects) : objects_(objects)
	{
		Build();
	}

	void ObjectTree::Build()
	{
		auto& root = folders_[Id{}];
		root.open = true;
		objects_.ForEach([&](const ObjectPtr& object) {
			if (IsFolder(*object))
				folders_[object->id].object = object.get();
		});
		Additions additions;
		std::vector<const Object*>* last = nullptr;
		Folder* lastFolder = nullptr;
		objects_.ForEach([&](const ObjectPtr& object) {
			if (IsFolder(*object))
				return;
			auto& folder = FolderFor(*object);
			if (&folder != lastFolder)
			{
				last = &additions[&folder];
				lastFolder = &folder;
			}
			last->push_back(object.get());
		});
		for (auto& [id, folder] : folders_)
		{
			if (folder.object)
				Attach(folder);
		}
		for (auto& [folder, objects] : additions)
			Add(*folder, objects);
	}

	/// Counts the ones whose folder isn't there
	ObjectTree::Folder& ObjectTree::FolderFor(const Object& object)
	{
		auto folder = folders_.find(object.folder);
		if (folder != folders_.end())
			return folder->second;
		++lost_;
		return folders_.at(Id{});
	}

	void ObjectTree::Change(Folder* folder, std::ptrdiff_t inside, std::ptrdiff_t rows)
	{
		for (bool shown = true; folder; folder = folder->parent)
		{
			folder->inside += static_cast<std::size_t>(inside);
			if (shown)
			{
				folder->rows += static_cast<std::size_t>(rows);
				if (folder->parent)
					folder->parent->startsMade = false;
			}
			shown = shown && folder->open;
		}
	}

	void ObjectTree::Attach(Folder& folder)
	{
		auto* parent = &FolderFor(*folder.object);
		for (auto* above = parent; above; above = above->parent)
		{
			if (above == &folder)
			{
				parent = &folders_.at(Id{});
				break;
			}
		}
		folder.parent = parent;
		auto place = std::ranges::lower_bound(parent->folders, &folder, [](const Folder* a, const Folder* b) { return Before(*a->object, *b->object); });
		parent->folders.insert(place, &folder);
		parent->startsMade = false;
		Change(parent, static_cast<std::ptrdiff_t>(folder.inside), static_cast<std::ptrdiff_t>(RowsOf(folder)));
	}

	void ObjectTree::Detach(Folder& folder)
	{
		auto* parent = std::exchange(folder.parent, nullptr);
		std::erase(parent->folders, &folder);
		parent->startsMade = false;
		if (parent->object == nullptr && folder.object->folder && !folders_.contains(folder.object->folder))
			--lost_;
		Change(parent, -static_cast<std::ptrdiff_t>(folder.inside), -static_cast<std::ptrdiff_t>(RowsOf(folder)));
	}

	void ObjectTree::Add(Folder& folder, std::vector<const Object*>& added)
	{
		auto less = [](const Object* a, const Object* b) { return Before(*a, *b); };
		Sort(added, less);
		auto& objects = folder.objects;
		std::vector<std::size_t> places(added.size());
		if (!objects.empty())
		{
			for (std::size_t i = 0; i < added.size(); ++i)
				places[i] = static_cast<std::size_t>(std::ranges::lower_bound(objects, added[i], less) - objects.begin());
		}
		// from the back, each run moved once
		std::size_t end = objects.size();
		objects.resize(objects.size() + added.size());
		for (std::size_t i = added.size(); i-- > 0;)
		{
			std::move_backward(objects.begin() + static_cast<std::ptrdiff_t>(places[i]), objects.begin() + static_cast<std::ptrdiff_t>(end),
				objects.begin() + static_cast<std::ptrdiff_t>(end + i + 1));
			objects[places[i] + i] = added[i];
			end = places[i];
		}
		const auto count = static_cast<std::ptrdiff_t>(added.size());
		Change(&folder, count, count);
	}

	void ObjectTree::Remove(Folder& folder, const std::vector<const Object*>& removed)
	{
		auto& objects = folder.objects;
		if (removed.size() * 16 > objects.size())
		{
			const std::unordered_set<const Object*> gone(removed.begin(), removed.end());
			std::erase_if(objects, [&](const Object* object) { return gone.contains(object); });
		}
		else
		{
			std::vector<std::size_t> places;
			for (auto* object : removed)
			{
				auto place = std::ranges::lower_bound(objects, object, [](const Object* a, const Object* b) { return Before(*a, *b); });
				if (place != objects.end() && *place == object)
					places.push_back(static_cast<std::size_t>(place - objects.begin()));
			}
			std::ranges::sort(places);
			auto begin = objects.begin();
			for (std::size_t i = 0; i < places.size(); ++i)
			{
				const auto next = i + 1 < places.size() ? places[i + 1] : objects.size();
				std::move(begin + static_cast<std::ptrdiff_t>(places[i] + 1), begin + static_cast<std::ptrdiff_t>(next), begin + static_cast<std::ptrdiff_t>(places[i] - i));
			}
			objects.resize(objects.size() - places.size());
		}
		const auto count = -static_cast<std::ptrdiff_t>(removed.size());
		Change(&folder, count, count);
	}

	void ObjectTree::Apply(const Edit& edit)
	{
		foundMade_ = false;
		// objects whose place is the same only need the new pointer
		const auto& changes = edit.changes;
		std::vector<char> stays(changes.size());
		Parts(changes.size(), [&](std::size_t first, std::size_t end) {
			for (auto i = first; i < end; ++i)
			{
				const auto &before = changes[i].before, &after = changes[i].after;
				stays[i] = before && after && before->folder == after->folder && before->name == after->name && !IsFolder(*before) && !IsFolder(*after);
			}
		});
		const bool many = changes.size() * 16 > objects_.Size();
		std::unordered_map<Folder*, std::vector<const gmx::editor::Change*>> same;
		std::unordered_map<Folder*, std::vector<const Object*>> removed;
		std::vector<const Object*> added;
		std::vector<const gmx::editor::Change*> folders;
		auto& root = folders_.at(Id{});
		auto placeOf = [&](const Object& object) {
			auto folder = folders_.find(object.folder);
			return folder != folders_.end() ? &folder->second : &root;
		};
		for (std::size_t i = 0; i < changes.size(); ++i)
		{
			const auto& change = changes[i];
			if (stays[i])
			{
				if (!many)
					same[placeOf(*change.before)].push_back(&change);
				continue;
			}
			const bool was = change.before && IsFolder(*change.before), is = change.after && IsFolder(*change.after);
			if (was || is)
				folders.push_back(&change);
			if (change.before && !was)
			{
				auto* folder = placeOf(*change.before);
				if (folder == &root && change.before->folder)
					--lost_;
				removed[folder].push_back(change.before.get());
			}
			if (change.after && !is)
				added.push_back(change.after.get());
		}

		auto renew = [&](std::vector<const Object*>& objects) {
			Parts(objects.size(), [&](std::size_t first, std::size_t end) {
				for (auto i = first; i < end; ++i)
				{
					// the ones that leave are taken out later
					const auto& now = objects_.Find(objects[i]->id);
					if (now && !IsFolder(*now) && now->folder == objects[i]->folder && now->name == objects[i]->name)
						objects[i] = now.get();
				}
			});
		};
		if (many)
		{
			// small ones beside each other, a big one on every core
			std::vector<Folder*> small;
			for (auto& [id, folder] : folders_)
			{
				if (folder.objects.size() < ManyObjects)
					small.push_back(&folder);
				else
					renew(folder.objects);
			}
			ForEach(small.size(), 8, Threads::All, [&](std::size_t i) { renew(small[i]->objects); });
		}
		for (auto& [folder, moved] : same)
		{
			auto& objects = folder->objects;
			if (moved.size() * 16 > objects.size())
			{
				renew(objects);
				continue;
			}
			for (auto* change : moved)
			{
				auto place = std::ranges::lower_bound(objects, change->before.get(), [](const Object* a, const Object* b) { return Before(*a, *b); });
				if (place != objects.end() && *place == change->before.get())
					*place = change->after.get();
			}
		}
		for (auto& [folder, objects] : removed)
			Remove(*folder, objects);

		// folders whose place is the same keep it, the others come out before any goes in
		std::vector<Folder*> attach;
		bool madeOne = false;
		for (auto* change : folders)
		{
			const bool was = change->before && IsFolder(*change->before), is = change->after && IsFolder(*change->after);
			if (was && is && change->before->folder == change->after->folder && change->before->name == change->after->name)
			{
				folders_.at(change->after->id).object = change->after.get();
				continue;
			}
			if (was)
				Detach(folders_.at(change->before->id));
		}
		for (auto* change : folders)
		{
			const bool was = change->before && IsFolder(*change->before), is = change->after && IsFolder(*change->after);
			if (is)
			{
				madeOne = madeOne || !was;
				auto& folder = folders_[change->after->id];
				folder.object = change->after.get();
				if (!folder.parent)
					attach.push_back(&folder);
			}
			else if (was)
			{
				// what's still in it goes to the top
				auto node = folders_.extract(change->before->id);
				auto& folder = node.mapped();
				added.insert(added.end(), folder.objects.begin(), folder.objects.end());
				for (auto* inner : folder.folders)
				{
					inner->parent = nullptr;
					attach.push_back(inner);
				}
			}
		}
		if (madeOne && lost_ > 0)
		{
			std::vector<const Object*> back;
			for (auto* object : root.objects)
			{
				if (object->folder && folders_.contains(object->folder))
					back.push_back(object);
			}
			lost_ -= back.size();
			added.insert(added.end(), back.begin(), back.end());
			if (!back.empty())
				Remove(root, back);
			for (auto* folder : std::vector(root.folders))
			{
				if (!folder->object->folder || !folders_.contains(folder->object->folder))
					continue;
				Detach(*folder);
				--lost_;
				attach.push_back(folder);
			}
		}
		// one that was in a folder that's gone too is there twice
		std::ranges::sort(attach);
		attach.erase(std::ranges::unique(attach).begin(), attach.end());
		for (auto* folder : attach)
		{
			if (!folder->parent)
				Attach(*folder);
		}

		Additions additions;
		for (auto* object : added)
			additions[&FolderFor(*object)].push_back(object);
		for (auto& [folder, objects] : additions)
			Add(*folder, objects);
	}

	const std::vector<std::size_t>& ObjectTree::Starts(const Folder& folder)
	{
		if (!folder.startsMade)
		{
			folder.starts.clear();
			std::size_t row = 0;
			for (auto* inner : folder.folders)
			{
				folder.starts.push_back(row);
				row += RowsOf(*inner);
			}
			folder.starts.push_back(row);
			folder.startsMade = true;
		}
		return folder.starts;
	}

	bool ObjectTree::Matches(const Object& object) const
	{
		return (!filter_ || filter_(object)) && (HasText(object.name, search_) || (object.entity && HasText(object.entity->classname, search_)));
	}

	bool ObjectTree::FindIn(const Folder& folder, Folder& found) const
	{
		found.object = folder.object;
		found.open = true;
		for (auto* inner : folder.folders)
		{
			auto& entry = found_[inner->object->id];
			if (!FindIn(*inner, entry))
			{
				found_.erase(inner->object->id);
				continue;
			}
			entry.parent = &found;
			found.folders.push_back(&entry);
			found.inside += entry.inside;
			found.rows += RowsOf(entry);
		}
		const auto& objects = folder.objects;
		std::vector<char> matches(objects.size());
		Parts(objects.size(), [&](std::size_t first, std::size_t end) {
			for (auto i = first; i < end; ++i)
				matches[i] = Matches(*objects[i]);
		});
		for (std::size_t i = 0; i < objects.size(); ++i)
		{
			if (matches[i])
				found.objects.push_back(objects[i]);
		}
		found.inside += found.objects.size();
		found.rows += found.objects.size();
		return found.rows > 0 || !folder.object || (!filter_ && Matches(*folder.object));
	}

	void ObjectTree::Find() const
	{
		found_.clear();
		// a folder's own rows stay where they are while others are added
		FindIn(folders_.at(Id{}), found_[Id{}]);
		foundMade_ = true;
	}

	const ObjectTree::Folder& ObjectTree::Shown() const
	{
		if (!Searching())
			return folders_.at(Id{});
		if (!foundMade_)
			Find();
		return found_.at(Id{});
	}

	std::size_t ObjectTree::RowCount() const
	{
		return Shown().rows;
	}

	void ObjectTree::VisitIn(const Folder& folder, int depth, bool hidden, std::size_t row, std::size_t first, std::size_t end,
		const std::function<void(std::size_t, const Row&)>& fn) const
	{
		const auto& starts = Starts(folder);
		if (first < row + starts.back())
		{
			auto from = first > row ? static_cast<std::size_t>(std::ranges::upper_bound(starts, first - row) - starts.begin()) - 1 : 0;
			for (auto i = from; i < folder.folders.size() && row + starts[i] < end; ++i)
			{
				const auto& inner = *folder.folders[i];
				const auto at = row + starts[i];
				if (at >= first)
					fn(at, {inner.object, depth, true, inner.open, inner.inside, hidden});
				if (inner.open && at + RowsOf(inner) > first)
					VisitIn(inner, depth + 1, hidden || inner.object->hidden, at + 1, first, end, fn);
			}
		}
		row += starts.back();
		for (auto i = first > row ? first - row : 0; i < folder.objects.size() && row + i < end; ++i)
			fn(row + i, {folder.objects[i], depth, false, false, 0, hidden});
	}

	void ObjectTree::Visit(std::size_t first, std::size_t count, const std::function<void(std::size_t, const Row&)>& fn) const
	{
		VisitIn(Shown(), 0, false, 0, first, first + count, fn);
	}

	ObjectTree::Row ObjectTree::At(std::size_t row) const
	{
		Row found;
		Visit(row, 1, [&](std::size_t, const Row& at) { found = at; });
		return found;
	}

	std::optional<std::size_t> ObjectTree::RowIn(const Folders& folders, const Object& object) const
	{
		std::size_t row = 0;
		const Folder* folder = nullptr;
		if (auto own = folders.find(object.id); own != folders.end())
			folder = &own->second;
		else
		{
			auto parent = folders.find(folders_.contains(object.folder) ? object.folder : Id{});
			if (parent == folders.end())
				return std::nullopt;
			folder = &parent->second;
			auto place = std::ranges::lower_bound(folder->objects, &object, [](const Object* a, const Object* b) { return Before(*a, *b); });
			if (place == folder->objects.end() || *place != &object || !folder->open)
				return std::nullopt;
			row = Starts(*folder).back() + static_cast<std::size_t>(place - folder->objects.begin()) + 1;
		}
		for (; folder->parent; folder = folder->parent)
		{
			const auto& above = *folder->parent;
			if (!above.open)
				return std::nullopt;
			row += Starts(above)[static_cast<std::size_t>(std::ranges::find(above.folders, folder) - above.folders.begin())] + 1;
		}
		return row - 1;
	}

	std::optional<std::size_t> ObjectTree::RowOf(Id id) const
	{
		const auto& object = objects_.Find(id);
		if (!object)
			return std::nullopt;
		Shown();
		return RowIn(Searching() ? found_ : folders_, *object);
	}

	bool ObjectTree::IsOpen(Id id) const
	{
		auto folder = folders_.find(id);
		return folder != folders_.end() && folder->second.open;
	}

	void ObjectTree::SetOpen(Id id, bool open, bool inside)
	{
		auto& folders = Searching() ? found_ : folders_;
		Shown();
		auto place = folders.find(id);
		if (place == folders.end() || !place->second.object)
			return;
		auto& folder = place->second;
		if (inside)
		{
			for (auto* inner : std::vector(folder.folders))
				SetOpen(inner->object->id, open, true);
		}
		if (folder.open == open)
			return;
		const auto rows = static_cast<std::ptrdiff_t>(folder.rows);
		folder.open = open;
		folder.parent->startsMade = false;
		Change(folder.parent, 0, open ? rows : -rows);
	}

	void ObjectTree::Reveal(Id id)
	{
		const auto& object = objects_.Find(id);
		if (!object)
			return;
		auto folder = folders_.find(object->folder);
		if (auto own = folders_.find(id); own != folders_.end())
			folder = folders_.find(own->second.parent->object ? own->second.parent->object->id : Id{});
		if (folder == folders_.end())
			return;
		for (auto* above = &folder->second; above && above->object; above = above->parent)
			SetOpen(above->object->id, true);
	}

	void ObjectTree::Search(std::string text)
	{
		search_ = Lowered(text);
		foundMade_ = false;
	}

	void ObjectTree::SetFilter(Filter filter)
	{
		filter_ = std::move(filter);
		foundMade_ = false;
	}

	void ObjectTree::ForEachFolder(const std::function<void(const Object&)>& fn) const
	{
		for (const auto& [id, folder] : folders_)
		{
			if (folder.object)
				fn(*folder.object);
		}
	}

	std::size_t ObjectTree::ObjectsInside(Id id) const
	{
		const auto folder = folders_.find(id);
		if (folder == folders_.end())
			return 0;
		auto count = folder->second.objects.size();
		for (const auto* inner : folder->second.folders)
			count += ObjectsInside(inner->object->id);
		return count;
	}

	void ObjectTree::InsideOf(Id id, const std::function<void(const Object&)>& fn, std::size_t& most) const
	{
		const auto place = folders_.find(id);
		if (place == folders_.end())
			return;
		const auto& folder = place->second;
		if (folder.object && most)
		{
			fn(*folder.object);
			--most;
		}
		for (std::size_t i = 0; i < folder.objects.size() && most; ++i, --most)
			fn(*folder.objects[i]);
		for (std::size_t i = 0; i < folder.folders.size() && most; ++i)
			InsideOf(folder.folders[i]->object->id, fn, most);
	}
}
