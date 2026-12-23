#include "editor_qt/logic/editor.h"

#include "editor/bounds.h"
#include "editor/files.h"
#include "editor_qt/logic/numbers.h"
#include "gmx/math/transform.h"

#include <algorithm>
#include <thread>
#include <utility>

namespace gmx::editor
{
	using math::Vector3d;

	std::string ViewState::Text() const
	{
		return NumberText(static_cast<int>(shading)) + " " + (sidebar ? "1" : "0") + " " + NumberText(sidebarTab) + " " + (overlays ? "1" : "0") + " " +
			(grid ? "1" : "0") + " " + (axes ? "1" : "0") + " " + (text ? "1" : "0") + " " + camera.Text();
	}

	ViewState ViewState::Parse(std::string_view text)
	{
		ViewState view;
		int values[7];
		for (int& value : values)
		{
			const auto end = text.find(' ');
			const auto number = ParseNumber(text.substr(0, end));
			if (end == text.npos || !number)
				return {};
			value = static_cast<int>(*number);
			text.remove_prefix(end + 1);
		}
		auto camera = Camera::Parse(text);
		if (!camera || values[0] < 0 || values[0] > 3)
			return {};
		view.camera = *camera;
		view.shading = static_cast<Shading>(values[0]);
		view.sidebar = values[1] != 0;
		view.sidebarTab = std::clamp(values[2], 0, 2);
		view.overlays = values[3] != 0;
		view.grid = values[4] != 0;
		view.axes = values[5] != 0;
		view.text = values[6] != 0;
		return view;
	}

	Editor::Editor()
	{
		libraries[0] = {"Materials", "material", {}};
		libraries[1] = {"Models", "box", {}};
		libraries[2] = {"Entities", "entity", {}};
		libraries[3] = {"Sounds", "sound", {}};
		Open(LoadedMap::New());
		AddCommands();
		AddViewCommands();
		AddMeshCommands();
	}

	LoadedMap LoadedMap::New()
	{
		LoadedMap map;
		map.session = std::make_unique<Session>();
		map.Prepare();
		return map;
	}

	LoadedMap LoadedMap::From(std::unique_ptr<Document> document, std::string name)
	{
		LoadedMap map;
		map.document = std::move(document);
		map.name = std::move(name);
		map.Prepare();
		return map;
	}

	std::expected<LoadedMap, std::string> LoadedMap::Read(const std::filesystem::path& path)
	{
		auto opened = Session::Open(path);
		if (!opened)
			return std::unexpected(opened.error());
		LoadedMap map;
		map.session = std::move(*opened);
		map.name = TextOf(path.filename());
		map.Prepare();
		return map;
	}

	void LoadedMap::Prepare()
	{
		const auto& all = Map().Objects();
		std::jthread other([&] { places = std::make_unique<SpatialIndex>(Map()); });
		tree = std::make_unique<ObjectTree>(all);
		all.ForEach([&](const ObjectPtr& object) { objects += !IsFolder(*object); });
	}

	LoadedMap Editor::Open(LoadedMap map)
	{
		auto was = std::exchange(map_, std::move(map));
		selection.Clear();
		mode = Mode::Object;
		changed_ = false;
		Map().Watch([this](const Edit& edit) { OnEdit(edit); });
		Tell(What::Map);
		Tell(What::Selection);
		return was;
	}

	void Editor::Save(const std::filesystem::path& path, Session::Done done)
	{
		if (!map_.session)
			return;
		map_.session->Save(path, std::move(done));
		map_.name = TextOf(path.filename());
		Tell(What::Tools);
	}

	void Editor::Discard()
	{
		if (!map_.session)
			return;
		const auto path = map_.session->Path();
		Open(LoadedMap::New());
		if (path.empty())
			return;
		std::error_code error;
		std::filesystem::remove(std::filesystem::path(path).replace_extension() / "autosave", error);
	}

	void Editor::OnEdit(const Edit& edit)
	{
		map_.tree->Apply(edit);
		bool selected = false;
		for (const auto& change : edit.changes)
		{
			map_.objects -= change.before && !IsFolder(*change.before);
			map_.objects += change.after && !IsFolder(*change.after);
			if (!change.after && selection.Has(change.Of()))
			{
				selection.Remove(change.Of());
				selected = true;
			}
		}
		if (!moving_)
			moved_.reset();
		if (!changing_)
			changed_ = false;
		if (mode == Mode::Edit && (!Active() || !std::holds_alternative<MeshPtr>(Active()->shape)))
			mode = Mode::Object;
		Tell(What::Objects);
		if (selected)
			Tell(What::Selection);
	}

	void Editor::Tell(What what)
	{
		if (what == What::Selection)
		{
			moved_.reset();
			selectedObjects_.reset();
			materialSlot = 0;
			pickedOutput = -1;
		}
		if (what == What::Selection && mode == Mode::Edit && (!Active() || !std::holds_alternative<MeshPtr>(Active()->shape)))
		{
			mode = Mode::Object;
			Tell(What::Tools);
		}
		for (const auto& watcher : watchers_)
			watcher(what);
	}

	const Object* Editor::Active() const
	{
		return selection.Active() ? Map().Objects().Find(selection.Active()).get() : nullptr;
	}

	bool Editor::IsHidden(const Object& object) const
	{
		const auto* at = &object;
		for (int depth = 0; at && depth < 64; ++depth)
		{
			if (at->hidden)
				return true;
			at = at->folder ? Map().Objects().Find(at->folder).get() : nullptr;
		}
		return false;
	}

	std::size_t Editor::SelectedObjects() const
	{
		if (!selectedObjects_)
		{
			selectedObjects_ = 0;
			for (auto id : selection.Ids())
			{
				const auto& object = Map().Objects().Find(id);
				*selectedObjects_ += object && !IsFolder(*object);
			}
		}
		return *selectedObjects_;
	}

	void Editor::Select(Id id, bool add)
	{
		if (!add)
		{
			if (id)
				selection.Only(id);
			else
				selection.Clear();
		}
		else if (selection.Has(id) && selection.Active() == id)
			selection.Remove(id);
		else if (id)
			selection.Add(id);
		Tell(What::Selection);
	}

	void Editor::SelectRows(std::size_t from, std::size_t to)
	{
		auto ids = selection.Ids();
		const auto first = std::min(from, to);
		map_.tree->Visit(first, std::max(from, to) - first + 1, [&](std::size_t, const ObjectTree::Row& row) { ids.insert(row.object->id); });
		selection.Set(std::move(ids));
		Tell(What::Selection);
	}

	void Editor::Change(std::string_view editName, bool again, const Document::Fn& fn)
	{
		changing_ = true;
		changed_ = again && changed_ ? Map().Again(fn) : Map().Do(editName, fn);
		changing_ = false;
	}

	void Editor::ChangeObject(std::string_view editName, bool again, Id id, const std::function<void(Object&)>& fn)
	{
		Change(editName, again, [&](Document::Draft& draft) {
			if (!draft.Find(id))
				return;
			auto object = *draft.Find(id);
			fn(object);
			draft.Put(std::move(object));
		});
	}

	Document::Fn Editor::Mover(Moved moved) const
	{
		return [this, moved](Document::Draft& draft) {
			if (moved.by == Vector3d{})
				return;
			for (auto id : selection.Ids())
			{
				const auto& found = draft.Find(id);
				if (!found || IsFolder(*found) || found->locked)
					continue;
				auto object = *found;
				if (moved.local)
					object.placement.origin = math::VectorTransform(moved.by, MatrixOf({object.placement.origin, object.placement.angles, {1.0, 1.0, 1.0}}));
				else
					object.placement.origin += moved.by;
				draft.Put(std::move(object));
			}
		};
	}

	void Editor::MoveSelected(const Vector3d& by, bool local)
	{
		moved_.reset();
		MoveAgain({by, local}, false);
	}

	void Editor::MoveAgain(const Moved& moved, bool again)
	{
		moving_ = true;
		Change("Move", again || moved_.has_value(), Mover(moved));
		moving_ = false;
		moved_ = moved;
		Tell(What::Tools);
	}

	void Editor::SetGrid(double size)
	{
		grid = std::clamp(size, 0.125, 16384.0);
		Tell(What::Tools);
	}

	void Editor::SetSpeed(double value)
	{
		speed = std::clamp(value, MinSpeed, MaxSpeed);
		Tell(What::Tools);
	}

	std::vector<ObjectPtr> Editor::SelectedWithInside() const
	{
		std::unordered_set<Id> ids;
		for (auto id : selection.Ids())
		{
			ids.insert(id);
			map_.tree->Inside(id, [&](const Object& object) { ids.insert(object.id); });
		}
		std::vector<ObjectPtr> objects;
		for (auto id : ids)
		{
			if (const auto& object = Map().Objects().Find(id))
				objects.push_back(object);
		}
		return objects;
	}

	void Editor::Copy()
	{
		clipboard_ = SelectedWithInside();
	}

	void Editor::Delete(std::string_view editName)
	{
		auto objects = SelectedWithInside();
		Map().Do(editName, [&](Document::Draft& draft) {
			for (const auto& object : objects)
				draft.Remove(object->id);
		});
	}

	void Editor::Put(std::string_view editName, const std::vector<ObjectPtr>& objects)
	{
		std::unordered_map<Id, Id> ids;
		for (const auto& object : objects)
			ids.emplace(object->id, Id::New());
		std::unordered_set<Id> added;
		Map().Do(editName, [&](Document::Draft& draft) {
			for (const auto& object : objects)
			{
				auto copy = *object;
				copy.id = ids.at(object->id);
				if (auto folder = ids.find(copy.folder); folder != ids.end())
					copy.folder = folder->second;
				else
					added.insert(copy.id);
				if (copy.folder && !ids.contains(object->folder) && !draft.Find(copy.folder))
					copy.folder = {};
				draft.Put(std::move(copy));
			}
		});
		const auto active = ids.find(selection.Active());
		selection.Set(std::move(added));
		if (active != ids.end() && selection.Has(active->second))
			selection.Add(active->second);
		else if (!selection.Empty())
			selection.Add(*selection.Ids().begin());
		Tell(What::Selection);
	}

	void Editor::Paste()
	{
		Put("Paste", clipboard_);
	}

	void Editor::Duplicate()
	{
		Put("Duplicate Objects", SelectedWithInside());
	}

	void Editor::Group()
	{
		const auto id = Id::New();
		Map().Do("Group", [&](Document::Draft& draft) {
			Object folder;
			folder.id = id;
			folder.name = "Group";
			if (const auto* active = Active())
				folder.folder = active->folder;
			for (auto each : selection.Ids())
			{
				const auto& found = draft.Find(each);
				// what's in a selected folder goes along with it
				if (!found || selection.Has(found->folder))
					continue;
				if (found->id == folder.folder)
					folder.folder = found->folder;
				auto object = *found;
				object.folder = id;
				draft.Put(std::move(object));
			}
			draft.Put(std::move(folder));
		});
		map_.tree->SetOpen(id, true);
		Select(id, false);
	}

	void Editor::Ungroup()
	{
		std::unordered_set<Id> folders;
		for (auto id : selection.Ids())
		{
			const auto& object = Map().Objects().Find(id);
			if (object && IsFolder(*object))
				folders.insert(id);
			else if (object && object->folder)
				folders.insert(object->folder);
		}
		std::unordered_set<Id> freed;
		Map().Do("Ungroup", [&](Document::Draft& draft) {
			for (auto id : folders)
			{
				map_.tree->Inside(id, [&](const Object& inner) {
					if (inner.folder != id || inner.id == id || folders.contains(inner.id))
						return;
					auto object = inner;
					while (folders.contains(object.folder))
						object.folder = Map().Objects().Find(object.folder)->folder;
					freed.insert(object.id);
					draft.Put(std::move(object));
				});
			}
			for (auto id : folders)
				draft.Remove(id);
		});
		selection.Set(std::move(freed));
		Tell(What::Selection);
	}

	void Editor::SetHidden(std::string_view editName, const std::function<bool(const Object&)>& which, bool hidden)
	{
		Map().Do(editName, [&](Document::Draft& draft) {
			Map().Objects().ForEach([&](const ObjectPtr& found) {
				if (found->hidden == hidden || !which(*found))
					return;
				auto object = *found;
				object.hidden = hidden;
				draft.Put(std::move(object));
			});
		});
	}
}
