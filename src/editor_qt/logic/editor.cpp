#include "editor_qt/logic/editor.h"
#include "editor_qt/logic/edge_operations.h"
#include "editor_qt/logic/knife_operations.h"
#include "editor_qt/logic/poly_build.h"

#include "editor/bounds.h"
#include "editor/files.h"
#include "editor/runs.h"
#include "editor_qt/logic/navigate.h"
#include "editor_qt/logic/numbers.h"
#include "editor_qt/logic/sculpt_mode.h"
#include "editor_qt/logic/select.h"
#include "editor_qt/logic/transform_commands.h"
#include "gmx/math/transform.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <thread>
#include <unordered_map>
#include <unordered_set>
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
		AddEdgeCommands(*this);
		AddKnifeCommands(*this);
		AddPolyBuild(*this);
		AddMakeCommands();
		AddSculpting(*this);
		AddTerrainMode(*this);
		AddTransforms(*this);
		AddSelecting(*this);
	}

	LoadedMap LoadedMap::New(const std::filesystem::path& unsaved)
	{
		LoadedMap map;
		map.session = std::make_unique<Session>(unsaved);
		map.Prepare();
		return map;
	}

	std::optional<LoadedMap> LoadedMap::Recover(const std::filesystem::path& unsaved)
	{
		LoadedMap map;
		map.session = Session::Recover(unsaved);
		if (!map.session)
			return std::nullopt;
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

	std::expected<LoadedMap, std::string> LoadedMap::Read(const std::filesystem::path& path, std::shared_ptr<FileLock> lock)
	{
		auto opened = Session::Open(path, std::move(lock));
		if (!opened)
			return std::unexpected(opened.error());
		LoadedMap map;
		map.session = std::move(*opened);
		map.cameras = ParseCameras(MapFile::ReadViews(path));
		map.Prepare();
		return map;
	}

	void LoadedMap::Prepare()
	{
		const SharedText player = "info_player_start";
		bool found = false;
		const auto& all = Map().Objects();
		std::jthread other([&] { places = std::make_unique<SpatialIndex>(Map()); });
		tree = std::make_unique<ObjectTree>(all);
		all.ForEach([&](const ObjectPtr& object) {
			objects += !IsFolder(*object);
			if (!object->entity || found)
				return;
			// a team's will do
			found = object->entity->classname == player;
			if (found || (!start && object->entity->classname.Str().starts_with("info_player_")))
				start = object->placement.origin;
		});
	}

	LoadedMap Editor::Open(LoadedMap map)
	{
		running_.reset();
		last_.reset();
		auto was = std::exchange(map_, std::move(map));
		selection.Clear();
		mode = Mode::Object;
		changed_ = false;
		senders_.reset();
		clicked_.reset();
		cursor = {};
		before_.clear();
		after_.clear();
		partsHistory_.Clear();
		parts_.reset();
		linked_.reset();
		linkedMesh_.reset();
		editing_ = {};
		shown_ = {.all = true};
		kept_.reset();
		keptIds_ = 0;
		lastState_ = state_ = Map().State();
		Map().Watch([this](const Edit& edit) { OnEdit(edit); });
		Tell(What::Map);
		Tell(What::Selection);
		return was;
	}

	std::string Editor::Name() const
	{
		if (!map_.session)
			return map_.name;
		const auto path = map_.session->Path();
		return path.empty() ? "Untitled" : TextOf(path.filename());
	}

	void Editor::AddRecent(const std::filesystem::path& path)
	{
		std::erase_if(recent, [&](const std::filesystem::path& other) { return SamePath(other, path); });
		recent.insert(recent.begin(), path);
		if (recent.size() > MostRecent)
			recent.resize(MostRecent);
	}

	void Editor::OnEdit(const Edit& edit)
	{
		const auto state = Map().State();
		const bool added = state > lastState_;
		if (added)
		{
			lastState_ = state;
			before_[state] = KeepSelection();
			if (parts_)
				partsHistory_.Leave(state_, editing_, *parts_);
			partsHistory_.Forget(state_, state);
		}
		state_ = state;
		map_.tree->Apply(edit);
		map_.objects = Map().Objects().Size() - map_.tree->FolderCount();
		selectedObjects_.reset();
		selectedFolders_.reset();
		if (constexpr std::size_t big = 4096; edit.changes.size() > big)
			senders_.reset();
		for (std::size_t i = 0; senders_ && i < edit.changes.size(); ++i)
		{
			const auto& [before, after] = edit.changes[i];
			if (before && after && before->entity == after->entity)
				continue;
			if (before && before->entity)
			{
				for (const auto& output : before->entity->outputs)
					(*senders_)[output.target].erase(before->id);
			}
			if (after && after->entity)
			{
				for (const auto& output : after->entity->outputs)
					(*senders_)[output.target].insert(after->id);
			}
		}
		bool selected = false;
		for (const auto& change : edit.changes)
		{
			shown_.ids.push_back(change.Of());
			if (shown_.touched.size() < MostLive)
				shown_.touched.push_back(change.Of());
			compiledChanged_ = compiledChanged_ || std::ranges::any_of(std::initializer_list<const ObjectPtr*>{&change.before, &change.after}, [&](const ObjectPtr* object) {
				if (!*object || IsPlainMesh(**object))
					return false;
				// only the ground at roads is in it
				return !std::holds_alternative<HeightmapPtr>((*object)->shape) || HasRoads();
			});
			// what's in it is hidden with it
			const auto& folder = change.before ? change.before : change.after;
			if (IsFolder(*folder) && (!change.before || !change.after || change.before->hidden != change.after->hidden || change.before->folder != change.after->folder))
				shown_.all = true;
			if (!change.after && selection.Has(change.Of()))
			{
				selection.Remove(change.Of());
				selected = true;
			}
		}
		if (!keeping_)
			last_.reset();
		if (!changing_)
			changed_ = false;
		if (!LeavesEditMode() && parts_)
		{
			if (const auto mesh = EditedMesh(); mesh && !parts_->Fits(*mesh))
				parts_ = std::make_shared<const MeshParts>(MeshParts::Of(*mesh, static_cast<PartKind>(selectMode), selectAlso));
		}
		if (added && parts_)
			partsHistory_.Start(state, editing_, *parts_);
		Tell(What::Objects);
		if (selected)
			Tell(What::Selection);
	}

	bool Editor::HasRoads() const
	{
		// a bigger map isn't compiled for the views
		if (map_.objects > MostLive)
			return false;
		bool any = false;
		Map().Objects().ForEach([&](const ObjectPtr& object) { any = any || ShapesGround(*object); });
		return any;
	}

	void Editor::Tell(What what)
	{
		if (what == What::Selection)
		{
			if (!keeping_)
				last_.reset();
			shown_.selection = true;
			selectedObjects_.reset();
			selectedFolders_.reset();
			materialSlot = 0;
			pickedOutput = -1;
		}
		if (what == What::Selection && LeavesEditMode())
			Tell(What::Tools);
		for (const auto& watcher : watchers_)
			watcher(what);
	}

	std::vector<ObjectPtr> Editor::SendersTo(const SharedText& name) const
	{
		if (!senders_)
		{
			senders_.emplace();
			std::vector<std::vector<std::pair<SharedText, Id>>> found(Table::BucketCount);
			ForEach(found.size(), 64, Threads::All, [&](std::size_t bucket) {
				for (const auto& object : Map().Objects().At(bucket))
				{
					if (!object->entity)
						continue;
					for (const auto& output : object->entity->outputs)
						found[bucket].emplace_back(output.target, object->id);
				}
			});
			for (const auto& some : found)
			{
				for (const auto& [target, id] : some)
					(*senders_)[target].insert(id);
			}
		}
		std::vector<ObjectPtr> objects;
		if (const auto place = senders_->find(name); place != senders_->end())
		{
			for (auto id : place->second)
				objects.push_back(Map().Objects().Find(id));
		}
		std::ranges::sort(objects, {}, [](const ObjectPtr& object) { return object->id; });
		return objects;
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

	void Editor::KeepTool()
	{
		if (mode != Mode::Sculpt)
			(mode == Mode::Object ? objectTool_ : editTool_) = tool;
	}

	void Editor::SetMode(Mode to)
	{
		Cancel();
		last_.reset();
		if (editing_)
			shown_.ids.push_back(editing_);
		KeepTool();
		mode = to;
		editing_ = to != Mode::Object ? selection.Active() : Id{};
		linked_.reset();
		linkedMesh_.reset();
		const auto mesh = EditedMesh();
		parts_ = to == Mode::Edit && mesh ? std::make_shared<const MeshParts>(MeshParts::Of(*mesh, static_cast<PartKind>(selectMode), selectAlso)) : nullptr;
		if (parts_)
			partsHistory_.Start(Map().State(), editing_, *parts_);
		shown_.ids.push_back(editing_);
		shown_.selection = true;
		tool = SculptedGround(*this) ? ground.tool : to == Mode::Sculpt ? InfoOf(sculpt.kind).id : to == Mode::Edit ? editTool_ : objectTool_;
		Tell(What::Tools);
	}

	bool Editor::LeavesEditMode()
	{
		if (mode == Mode::Object || (Active() && selection.Active() == editing_ && (std::holds_alternative<MeshPtr>(Active()->shape) || SculptedGround(*this))))
			return false;
		KeepTool();
		mode = Mode::Object;
		shown_.ids.push_back(editing_);
		shown_.selection = true;
		editing_ = {};
		parts_.reset();
		linked_.reset();
		linkedMesh_.reset();
		tool = objectTool_;
		return true;
	}

	const std::vector<Id>& Editor::SelectedFolders() const
	{
		if (!selectedFolders_)
		{
			auto& folders = selectedFolders_.emplace();
			if (selection.Size() < map_.tree->FolderCount())
			{
				for (auto id : selection.Ids())
				{
					if (const auto& object = Map().Objects().Find(id); object && IsFolder(*object))
						folders.push_back(id);
				}
			}
			else
			{
				map_.tree->ForEachFolder([&](const Object& folder) {
					if (selection.Has(folder.id))
						folders.push_back(folder.id);
				});
			}
		}
		return *selectedFolders_;
	}

	bool Editor::IsSelected(const Object& object) const
	{
		if (selection.Has(object.id))
			return true;
		if (SelectedFolders().empty())
			return false;
		const auto* at = &object;
		for (int depth = 0; at && at->folder && depth < 64; ++depth)
		{
			if (selection.Has(at->folder))
				return true;
			at = Map().Objects().Find(at->folder).get();
		}
		return false;
	}

	std::vector<ObjectPtr> Editor::SomeSelected(std::size_t most) const
	{
		std::vector<ObjectPtr> some;
		for (auto id = selection.Ids().begin(); id != selection.Ids().end() && some.size() < most; ++id)
		{
			const auto& object = Map().Objects().Find(*id);
			if (!object || !IsFolder(*object))
				some.push_back(object);
			else
				map_.tree->Inside(*id, [&](const Object& inner) { some.push_back(Map().Objects().Find(inner.id)); }, most - some.size());
		}
		std::erase(some, nullptr);
		return some;
	}

	std::size_t Editor::SelectedObjects() const
	{
		if (selectedObjects_)
			return *selectedObjects_;
		const auto& folders = SelectedFolders();
		auto inOne = [&](Id id) {
			const auto& object = Map().Objects().Find(id);
			const auto& folder = object && object->folder ? Map().Objects().Find(object->folder) : ObjectPtr();
			return folder && IsSelected(*folder);
		};
		std::size_t count = selection.Size() - folders.size();
		if (!folders.empty())
		{
			// one that's in a selected folder is counted there
			if (count)
			{
				const IdSet all = selection.Ids();
				for (auto id : all)
					count -= !IsFolder(*Map().Objects().Find(id)) && inOne(id);
			}
			for (auto id : folders)
				count += inOne(id) ? 0 : map_.tree->ObjectsInside(id);
		}
		selectedObjects_ = count;
		return count;
	}

	void Editor::Select(Id id, bool add)
	{
		if (!add)
			selection.Only(id);
		else if (!id)
			return;
		else if (selection.Has(id))
			selection.Remove(id);
		else
			selection.Add(id);
		Tell(What::Selection);
	}

	void Editor::Click(const ViewState& in, const Camera& camera, double x, double y, bool add)
	{
		// parts of the mesh are picked there
		if (mode != Mode::Object)
			return;
		const auto found = SelectableAt(*this, in, camera, x, y);
		const auto was = std::exchange(clicked_, std::nullopt);
		if (found.empty())
		{
			if (!add)
				Select({}, false);
			return;
		}
		auto id = found.front()->id;
		if (add)
		{
			if (!selection.Has(id) || selection.Active() == id)
				return Select(id, true);
			selection.Add(id);
			return Tell(What::Selection);
		}
		if (was && was->camera == camera && std::hypot(was->x - x, was->y - y) <= 4.0 && selection.Size() == 1)
		{
			const auto now = std::ranges::find(found, selection.Active(), [](const ObjectPtr& object) { return object->id; });
			if (now != found.end())
				id = (now + 1 == found.end() ? found.front() : *(now + 1))->id;
		}
		clicked_ = Clicked{camera, x, y};
		Select(id, false);
	}

	void Editor::ClickForMenu(const ViewState& in, const Camera& camera, double x, double y)
	{
		if (mode != Mode::Object)
			return;
		const auto found = SelectableAt(*this, in, camera, x, y);
		if (!found.empty() && std::ranges::none_of(found, [this](const ObjectPtr& object) { return IsSelected(*object); }))
			Select(found.front()->id, false);
	}

	void Editor::SelectAll(bool invert)
	{
		SelectedFolders();
		IdSet hidden;
		map_.tree->ForEachFolder([&](const Object& folder) {
			if (IsHidden(folder))
				hidden.insert(folder.id);
		});
		std::vector<std::vector<Id>> found(Table::BucketCount);
		ForEach(found.size(), 64, Threads::All, [&](std::size_t bucket) {
			for (const auto& object : Map().Objects().At(bucket))
			{
				if (!object->hidden && !IsFolder(*object) && !hidden.contains(object->folder) && !(invert && IsSelected(*object)))
					found[bucket].push_back(object->id);
			}
		});
		IdSet ids;
		ids.reserve(ObjectCount());
		for (const auto& some : found)
		{
			for (auto id : some)
				ids.insert(id);
		}
		const auto active = selection.Active();
		selection.Set(std::move(ids));
		// else one the list shows already
		if (selection.Active() != active)
		{
			Id first;
			map_.tree->Visit(0, 256, [&](std::size_t, const ObjectTree::Row& row) { first = !first && selection.Has(row.object->id) ? row.object->id : first; });
			if (first)
				selection.Add(first);
		}
		Tell(What::Selection);
	}

	Editor::SelectionPtr Editor::KeepSelection()
	{
		if (!kept_ || kept_->Version() != selection.Version())
		{
			kept_ = std::make_shared<const Selection>(selection);
			keptIds_ += selection.Size() + 8;
			// 16 bytes or so each
			if (constexpr std::size_t most = 4'000'000; keptIds_ > most)
			{
				before_.clear();
				after_.clear();
				keptIds_ = selection.Size();
			}
		}
		return kept_;
	}

	bool Editor::CanUndo(bool again) const
	{
		return (again ? Map().NextRedo() : Map().NextUndo()) || (parts_ && partsHistory_.CanGo(Map().State(), editing_, again));
	}

	void Editor::PutBackParts(MeshParts parts)
	{
		last_.reset();
		selectMode = static_cast<int>(parts.kind);
		selectAlso = parts.also;
		parts_ = std::make_shared<const MeshParts>(std::move(parts));
		Tell(What::Tools);
		Tell(What::View);
	}

	void Editor::Undo(bool again)
	{
		Cancel();
		auto& map = Map();
		auto state = map.State();
		// what was selected since the last edit first
		if (const auto mesh = EditedMesh(); mesh && parts_)
		{
			if (auto parts = partsHistory_.Go(state, editing_, *mesh, again))
				return PutBackParts(std::move(*parts));
		}
		if (again)
			map.Redo();
		else
		{
			after_[state] = KeepSelection();
			map.Undo();
		}
		if (const auto mesh = EditedMesh(); mesh && parts_)
		{
			if (auto parts = partsHistory_.At(map.State(), editing_, *mesh))
				PutBackParts(std::move(*parts));
		}
		const auto& from = again ? after_ : before_;
		const auto kept = from.find(again ? map.State() : state);
		if (kept == from.end() || kept->second->Version() == selection.Version())
			return;
		kept_ = kept->second;
		selection = *kept_;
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

	void Editor::Pick(std::size_t library, std::string item)
	{
		picked[library] = std::move(item);
		Tell(What::Tools);
	}

	const std::string& Editor::Material() const
	{
		static const std::string fallback = "dev/dev_measuregeneric01b";
		return picked[0].empty() ? fallback : picked[0];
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
		std::vector<ObjectPtr> objects;
		if (SelectedObjects() > ObjectCount() / 16)
		{
			std::vector<std::vector<ObjectPtr>> found(Table::BucketCount);
			ForEach(found.size(), 64, Threads::All, [&](std::size_t bucket) {
				for (const auto& object : Map().Objects().At(bucket))
				{
					if (IsSelected(*object))
						found[bucket].push_back(object);
				}
			});
			objects.reserve(selection.Size());
			for (auto& some : found)
				std::ranges::move(some, std::back_inserter(objects));
			return objects;
		}
		auto ids = selection.Ids();
		for (auto id : SelectedFolders())
			map_.tree->Inside(id, [&](const Object& object) { ids.insert(object.id); });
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
		std::vector<gmx::editor::Change> changes;
		for (auto& object : SelectedWithInside())
			changes.push_back({std::move(object), nullptr});
		Map().Do(editName, std::move(changes));
	}

	Copies CopiesOf(const std::vector<ObjectPtr>& objects, Id active, const Table& map)
	{
		std::unordered_map<Id, Id> ids;
		for (const auto& object : objects)
			ids.emplace(object->id, Id::New());
		Copies copies;
		for (const auto& object : objects)
		{
			auto& copy = copies.objects.emplace_back(*object);
			copy.id = ids.at(object->id);
			if (const auto folder = ids.find(copy.folder); folder != ids.end())
				copy.folder = folder->second;
			else
			{
				copies.outer.insert(copy.id);
				if (copy.folder && !map.Find(copy.folder))
					copy.folder = {};
			}
		}
		if (const auto found = ids.find(active); found != ids.end() && copies.outer.contains(found->second))
			copies.active = found->second;
		return copies;
	}

	void Editor::Put(std::string_view editName, const std::vector<ObjectPtr>& objects)
	{
		auto copies = CopiesOf(objects, selection.Active(), Map().Objects());
		Map().Do(editName, [&](Document::Draft& draft) {
			for (auto& copy : copies.objects)
				draft.Put(std::move(copy));
		});
		selection.Set(std::move(copies.outer));
		if (copies.active)
			selection.Add(copies.active);
		Tell(What::Selection);
	}

	void Editor::Paste()
	{
		Put("Paste", clipboard_);
	}

	void Editor::Group()
	{
		const auto id = Id::New();
		Map().Do("Group", [&](Document::Draft& draft) {
			Object folder;
			folder.id = id;
			folder.name = "Group";
			// where all of them are, else where the active one is
			std::optional<Id> shared;
			for (auto each : selection.Ids())
			{
				const auto& found = draft.Find(each);
				if (found && !selection.Has(found->folder))
					shared = !shared || *shared == found->folder ? found->folder : Id{};
			}
			folder.folder = shared.value_or(Id{});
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
		IdSet freed;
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

	void Editor::ChangeEach(std::string_view editName, const std::function<bool(const Object&)>& which, const std::function<void(Object&)>& fn)
	{
		std::vector<std::vector<gmx::editor::Change>> found(Table::BucketCount);
		ForEach(found.size(), 64, Threads::All, [&](std::size_t bucket) {
			for (const auto& object : Map().Objects().At(bucket))
			{
				if (!which(*object))
					continue;
				auto changed = std::make_shared<Object>(*object);
				fn(*changed);
				found[bucket].push_back({object, std::move(changed)});
			}
		});
		std::vector<gmx::editor::Change> changes;
		for (auto& some : found)
			std::ranges::move(some, std::back_inserter(changes));
		Map().Do(editName, std::move(changes));
	}
}
