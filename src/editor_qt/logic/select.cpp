#include "editor_qt/logic/select.h"

#include "editor/bounds.h"
#include "editor/runs.h"
#include "editor_qt/logic/navigate.h"
#include "editor_qt/logic/select_operations.h"
#include "gmx/math/transform.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace gmx::editor
{
	using Values = SettingsOperation::Values;

	namespace
	{
		constexpr auto* MeshPlace = "Mesh";
		constexpr auto* ObjectPlace = "Object Mode";

		struct State
		{
			std::shared_ptr<double> radius = std::make_shared<double>(25.0);
			/// Where the last click in Edit Mode was, and what it picked
			double x = 0.0;
			double y = 0.0;
			Camera camera;
			MeshPtr mesh;
			PartAt picked;
		};

		/// fn( selector ) changes what's selected in the stage's mesh
		template <class Fn>
		void Change(Stage& stage, Fn&& fn)
		{
			const auto mesh = stage.Mesh();
			const auto links = stage.editor.EditMeshOf();
			if (!mesh || !links || !stage.partsBefore)
				return;
			PartsSelector selector(*stage.partsBefore, *mesh, *links);
			fn(selector);
			stage.SetParts(std::make_shared<const MeshParts>(selector.Finish()));
		}

		void Do(Editor& editor, std::string name, std::vector<SelectSetting> settings, std::function<void(PartsSelector&, const Values&)> fn)
		{
			editor.Start(std::make_unique<SettingsOperation>(std::move(name), std::move(settings), [fn = std::move(fn)](Stage& stage, const Values& values) {
				Change(stage, [&](PartsSelector& selector) { fn(selector, values); });
			}));
		}

		std::vector<SelectSetting> DelimitSettings()
		{
			return {CheckSetting("Normal", false), CheckSetting("Material", false), CheckSetting("UVs", false)};
		}
		Delimit DelimitOf(const Values& values, std::size_t from = 0)
		{
			return {values.Is(from), values.Is(from + 1), values.Is(from + 2)};
		}

		Compare CompareOf(const std::string& text)
		{
			return text == "greater" ? Compare::Greater : text == "less" ? Compare::Less : text == "different" ? Compare::Different : Compare::Equal;
		}

		// ---- Clicks ----

		void ClickPart(Editor& editor, State& state, const Pointer& at, const Camera& camera)
		{
			const auto mesh = editor.EditedMesh();
			const auto links = editor.EditMeshOf();
			const auto parts = editor.Parts();
			if (!mesh || !links || !parts || !at.view)
				return;
			PartsSelector selector(*parts, *mesh, *links);
			if (at.alt)
			{
				const auto edge = PartUnder(editor, *at.view, camera, at.x, at.y, MeshParts::Bit(PartKind::Edges));
				if (!edge)
					return;
				selector.Loop(edge.index, at.ctrl, at.shift);
				if (parts->kind == PartKind::Vertices)
				{
					// its end that's nearer to the mouse
					const auto matrix = MatrixOf(editor.Shown(editor.Editing())->placement);
					const auto away = [&](std::uint32_t vertex) {
						const auto seen = camera.See(math::VectorTransform(links->Position(vertex), matrix), at.view->height);
						return std::hypot(seen.x - at.x, seen.y - at.y);
					};
					const auto [a, b] = mesh->edges[edge.index];
					selector.SetActive(PartKind::Vertices, away(a) <= away(b) ? a : b);
				}
				else if (parts->kind == PartKind::Edges)
					selector.SetActive(PartKind::Edges, edge.index);
				else if (const auto face = PartUnder(editor, *at.view, camera, at.x, at.y, MeshParts::Bit(PartKind::Faces)))
					selector.SetActive(PartKind::Faces, face.index);
				return editor.SetParts(selector.Finish());
			}
			const bool again = state.mesh == mesh && state.camera == camera && std::hypot(state.x - at.x, state.y - at.y) <= 3.0;
			auto picked = PartUnder(editor, *at.view, camera, at.x, at.y, parts->Kinds(), again ? state.picked : PartAt());
			state.x = at.x;
			state.y = at.y;
			state.camera = camera;
			state.mesh = mesh;
			state.picked = picked;
			if (at.ctrl && picked)
			{
				const auto kind = parts->active != MeshParts::None ? parts->kind : parts->otherKind;
				if (const auto from = parts->Active(kind); from != MeshParts::None)
				{
					if (picked.kind != kind)
						picked = PartUnder(editor, *at.view, camera, at.x, at.y, MeshParts::Bit(kind));
					if (!picked)
						return;
					return Do(editor, "Pick Shortest Path", {CheckSetting("Face Stepping", false), CheckSetting("Topology Distance", false), CheckSetting("Fill Region", at.shift)},
						[kind, from, to = picked.index](PartsSelector& each, const Values& values) { each.Path(kind, from, to, {values.Is(0), values.Is(1), values.Is(2)}); });
				}
			}
			const bool add = at.shift || at.ctrl;
			if (!picked)
			{
				if (add)
					return;
				selector.Clear();
				return editor.SetParts(selector.Finish());
			}
			if (picked.kind == PartKind::Faces)
				editor.materialSlot = static_cast<int>(mesh->Material(picked.index));
			const bool on = !(at.shift && parts->All(picked.kind)[picked.index]);
			if (!add)
				selector.Clear();
			selector.Put(picked.kind, picked.index, on);
			if (on)
				selector.SetActive(picked.kind, picked.index);
			editor.SetParts(selector.Finish());
		}

		void ClickObject(Editor& editor, const Pointer& at, const Camera& camera)
		{
			const auto* active = editor.Active();
			// all that's in the group it's in
			if (at.twice && !at.shift && active && active->folder)
				return editor.Select(active->folder, false);
			editor.Click(*at.view, camera, at.x, at.y, at.shift);
		}

		// ---- Objects by what they're like ----

		const SharedText* ModelOf(const Object& object)
		{
			if (object.entity)
			{
				for (const auto& [name, value] : object.entity->settings)
				{
					if (name == "model")
						return &value;
				}
			}
			return nullptr;
		}
		std::string_view ModelNameOf(const Object& object)
		{
			if (const auto* copies = std::get_if<CopiesPtr>(&object.shape); copies && *copies)
				return (*copies)->model;
			const auto* model = ModelOf(object);
			return model ? std::string_view(model->Str()) : std::string_view();
		}

		std::string_view MaterialOf(const Editor& editor, const Object& object)
		{
			const auto* mesh = std::get_if<MeshPtr>(&object.shape);
			if (!mesh || !*mesh || (*mesh)->materials.empty())
				return {};
			const auto& all = (*mesh)->materials;
			const auto slot = static_cast<std::size_t>(std::max(0, editor.materialSlot));
			return all[slot < all.size() ? slot : 0];
		}

		bool SameShape(const Shape& a, const Shape& b)
		{
			if (a == b)
				return true;
			const auto *one = std::get_if<MeshPtr>(&a), *two = std::get_if<MeshPtr>(&b);
			return one && two && *one && *two && (*one)->VertexCount() == (*two)->VertexCount() && (*one)->FaceCount() == (*two)->FaceCount() && (*one)->materials == (*two)->materials &&
				(*one)->positions == (*two)->positions && (*one)->cornerVerts == (*two)->cornerVerts && (*one)->faceSize == (*two)->faceSize;
		}

		/// Those that can be selected and which( object ) is true for, which is called on several threads
		std::vector<ObjectPtr> Those(const Editor& editor, const std::function<bool(const Object&)>& which)
		{
			std::vector<std::vector<ObjectPtr>> found(Table::BucketCount);
			ForEach(found.size(), 64, Threads::All, [&](std::size_t bucket) {
				std::unordered_map<Id, bool> folders;
				const std::function<bool(Id)> open = [&](Id id) {
					if (!id)
						return true;
					const auto [place, fresh] = folders.try_emplace(id, true);
					if (!fresh)
						return place->second;
					const auto& folder = editor.Map().Objects().Find(id);
					const bool is = !folder || (!folder->hidden && !folder->locked && open(folder->folder));
					folders[id] = is;
					return is;
				};
				for (const auto& object : editor.Map().Objects().At(bucket))
				{
					if (!object->hidden && !object->locked && !IsFolder(*object) && which(*object) && open(object->folder))
						found[bucket].push_back(object);
				}
			});
			std::vector<ObjectPtr> all;
			for (auto& some : found)
				std::ranges::move(some, std::back_inserter(all));
			return all;
		}

		const std::vector<Choice>& Groupings()
		{
			static const std::vector<Choice> all{{"model", "Model"}, {"material", "Material"}, {"class", "Class"}, {"folder", "Folder"}};
			return all;
		}
		const std::vector<Choice>& Links()
		{
			static const std::vector<Choice> all{{"data", "Object Data"}, {"material", "Material"}};
			return all;
		}

		bool CanGroup(const Editor& editor, const std::string& by)
		{
			const auto* active = editor.mode == Mode::Object ? editor.Active() : nullptr;
			if (!active || IsFolder(*active))
				return false;
			return by == "model" ? !ModelNameOf(*active).empty() : by == "material" ? !MaterialOf(editor, *active).empty() : by == "class" ? active->entity != nullptr :
				by == "folder" ? static_cast<bool>(active->folder) : !std::holds_alternative<std::monostate>(active->shape);
		}

		void SelectAlike(Stage& stage, const std::string& by, bool extend)
		{
			const auto& editor = stage.editor;
			const auto active = editor.Map().Objects().Find(stage.before.Active());
			if (!active)
				return;
			std::function<bool(const Object&)> which;
			if (by == "model")
			{
				which = [model = ModelNameOf(*active)](const Object& object) { return !model.empty() && ModelNameOf(object) == model; };
			}
			else if (by == "material")
			{
				which = [material = MaterialOf(editor, *active)](const Object& object) {
					const auto* mesh = std::get_if<MeshPtr>(&object.shape);
					return !material.empty() && mesh && *mesh && std::ranges::find((*mesh)->materials, material) != (*mesh)->materials.end();
				};
			}
			else if (by == "class")
				which = [&active](const Object& object) { return active->entity && object.entity && object.entity->classname == active->entity->classname; };
			else if (by == "folder")
				which = [&active](const Object& object) { return object.folder == active->folder; };
			else
				which = [&active](const Object& object) { return !std::holds_alternative<std::monostate>(object.shape) && SameShape(object.shape, active->shape); };
			auto selection = SelectObjects(editor, stage.before, Those(editor, which), extend ? SelectHow::Add : SelectHow::Set);
			if (selection.Has(active->id))
				selection.Add(active->id);
			stage.SetSelection(std::move(selection));
		}

		// ---- Commands ----

		struct SimilarKind
		{
			const char* id;
			const char* text;
			SimilarBy by;
			bool compares;
			bool measures;
		};
		constexpr SimilarKind Similars[] = {
			{"mesh.similar_vertex_normal", "Normal", SimilarBy::VertexNormal, false, true},
			{"mesh.similar_vertex_faces", "Amount of Adjacent Faces", SimilarBy::VertexFaces, true, false},
			{"mesh.similar_vertex_edges", "Amount of Connecting Edges", SimilarBy::VertexEdges, true, false},
			{"mesh.similar_edge_length", "Length", SimilarBy::EdgeLength, true, true},
			{"mesh.similar_edge_direction", "Direction", SimilarBy::EdgeDirection, false, true},
			{"mesh.similar_edge_faces", "Amount of Faces Around an Edge", SimilarBy::EdgeFaces, true, false},
			{"mesh.similar_edge_angle", "Face Angles", SimilarBy::EdgeAngle, true, true},
			{"mesh.similar_material", "Material", SimilarBy::Material, false, false},
			{"mesh.similar_area", "Area", SimilarBy::Area, true, true},
			{"mesh.similar_sides", "Polygon Sides", SimilarBy::Sides, true, false},
			{"mesh.similar_perimeter", "Perimeter", SimilarBy::Perimeter, true, true},
			{"mesh.similar_normal", "Normal", SimilarBy::FaceNormal, false, true},
			{"mesh.similar_coplanar", "Coplanar", SimilarBy::Coplanar, false, true},
		};
		PartKind KindOf(SimilarBy by)
		{
			return by <= SimilarBy::VertexEdges ? PartKind::Vertices : by <= SimilarBy::EdgeAngle ? PartKind::Edges : PartKind::Faces;
		}

		Menu SimilarMenu(std::uint8_t kinds)
		{
			Menu menu;
			for (const auto kind : {PartKind::Vertices, PartKind::Edges, PartKind::Faces})
			{
				if (!(kinds & MeshParts::Bit(kind)))
					continue;
				if (!menu.empty())
					menu.push_back({});
				for (const auto& each : Similars)
				{
					if (KindOf(each.by) == kind)
						menu.push_back({each.id, {}, {}});
				}
			}
			return menu;
		}

		Menu AlikeMenu(const char* start, const std::vector<Choice>& choices)
		{
			Menu menu;
			for (const auto& choice : choices)
				menu.push_back({start + choice.value, {}, {}});
			return menu;
		}

		void AddMeshSelecting(Editor& editor)
		{
			const auto edits = [&editor] { return editor.mode == Mode::Edit && editor.Parts() != nullptr; };
			const auto has = [&editor, edits] { return edits() && !editor.Parts()->Empty(); };
			const auto add = [&](const char* id, const char* text, const char* keys, std::function<void()> run, std::function<bool()> canRun, bool repeats = false) {
				editor.commands.Add({id, text, MeshPlace, ParseKeys(keys), {}, std::move(run), std::move(canRun), nullptr, repeats});
			};
			const auto extend = [](PartsSelector& selector, bool on) {
				if (!on)
					selector.Clear();
			};

			add("mesh.select_more", "More", "Ctrl Numpad +", [&editor] {
				Do(editor, "Select More", {CheckSetting("Face Step", true)}, [](PartsSelector& each, const Values& values) { each.More(values.Is(0)); });
			}, has, true);
			add("mesh.select_less", "Less", "Ctrl Numpad -", [&editor] {
				Do(editor, "Select Less", {CheckSetting("Face Step", true)}, [](PartsSelector& each, const Values& values) { each.Less(values.Is(0)); });
			}, has, true);
			add("mesh.select_linked", "Linked", "Ctrl L", [&editor] {
				Do(editor, "Select Linked All", DelimitSettings(), [](PartsSelector& each, const Values& values) { each.Linked(DelimitOf(values)); });
			}, has);
			add("mesh.select_linked_pick", "Select Linked", "L", [&editor] {
				const auto& at = editor.pointer;
				const auto from = PartUnder(editor, *at.view, at.view->camera, at.x, at.y, editor.Parts()->Kinds());
				if (!from)
					return;
				auto settings = DelimitSettings();
				settings.push_back(CheckSetting("Deselect", false));
				Do(editor, "Select Linked", std::move(settings), [from](PartsSelector& each, const Values& values) { each.LinkedFrom(from.kind, from.index, !values.Is(3), DelimitOf(values)); });
			}, [&editor, edits] { return edits() && editor.view && editor.pointer.view == editor.view; });
			add("mesh.select_linked_flat", "Linked Flat Faces", "", [&editor] {
				Do(editor, "Select Linked Flat Faces", {NumberSetting("Sharpness", 1.0, 0.01, 180.0, 1.0, "\u00b0")}, [](PartsSelector& each, const Values& values) { each.LinkedFlat(values.Number(0)); });
			}, [&editor, edits] { return edits() && editor.Parts()->Count(PartKind::Faces) > 0; });
			add("mesh.select_loops", "Edge Loops", "", [&editor] {
				Do(editor, "Multi Select Loops", {CheckSetting("Ring", false)}, [](PartsSelector& each, const Values& values) { each.Loops(values.Is(0)); });
			}, [&editor, has] { return has() && editor.Parts()->kind != PartKind::Faces; });
			add("mesh.select_rings", "Edge Rings", "", [&editor] {
				Do(editor, "Multi Select Loops", {CheckSetting("Ring", true)}, [](PartsSelector& each, const Values& values) { each.Loops(values.Is(0)); });
			}, [&editor, has] { return has() && editor.Parts()->kind != PartKind::Faces; });
			add("mesh.select_boundary", "Select Boundary Loop", "", [&editor] {
				Do(editor, "Select Boundary Loop", {}, [](PartsSelector& each, const Values&) { each.BoundaryLoop(); });
			}, [&editor, edits] { return edits() && editor.Parts()->Count(PartKind::Faces) > 0; });

			add("mesh.select_non_manifold", "Non Manifold", "", [&editor, extend] {
				Do(editor, "Select Non-Manifold", {CheckSetting("Extend", true), CheckSetting("Wire", true), CheckSetting("Boundaries", true), CheckSetting("Multiple Faces", true), CheckSetting("Non Contiguous", true),
					CheckSetting("Vertices", true)}, [extend](PartsSelector& each, const Values& values) {
					extend(each, values.Is(0));
					each.NonManifold({values.Is(1), values.Is(2), values.Is(3), values.Is(4), values.Is(5)});
				});
			}, [&editor, edits] { return edits() && editor.Parts()->kind != PartKind::Faces; });
			add("mesh.select_loose", "Loose Geometry", "", [&editor, extend] {
				Do(editor, "Select Loose Geometry", {CheckSetting("Extend", false)}, [extend](PartsSelector& each, const Values& values) {
					extend(each, values.Is(0));
					each.Loose();
				});
			}, edits);
			add("mesh.select_interior", "Interior Faces", "", [&editor] {
				Do(editor, "Select Interior Faces", {}, [](PartsSelector& each, const Values&) { each.Interior(); });
			}, edits);
			add("mesh.select_by_sides", "Faces by Sides", "", [&editor, extend] {
				Do(editor, "Select Faces by Sides", {NumberSetting("Number of Vertices", 4.0, 3.0, 100000.0, 1.0),
					ChoiceSetting("Type", "equal", {{"less", "Less Than"}, {"equal", "Equal To"}, {"greater", "Greater Than"}, {"different", "Not Equal To"}}), CheckSetting("Extend", true)},
					[extend](PartsSelector& each, const Values& values) {
						extend(each, values.Is(2));
						each.BySides(static_cast<std::uint32_t>(values.Number(0)), CompareOf(values.Text(1)));
					});
			}, edits);
			add("mesh.select_sharp", "Sharp Edges", "", [&editor] {
				Do(editor, "Select Sharp Edges", {NumberSetting("Sharpness", 30.0, 0.01, 180.0, 1.0, "\u00b0")}, [](PartsSelector& each, const Values& values) { each.Sharp(values.Number(0)); });
			}, edits);
			add("mesh.select_random", "Select Random", "", [&editor] {
				Do(editor, "Select Random", {NumberSetting("Ratio", 0.5, 0.0, 1.0, 0.01), NumberSetting("Random Seed", 0.0, 0.0, 1000000.0, 1.0),
					ChoiceSetting("Action", "select", {{"select", "Select"}, {"deselect", "Deselect"}})},
					[](PartsSelector& each, const Values& values) { each.Random(values.Number(0), static_cast<std::uint32_t>(values.Number(1)), values.Text(2) == "select"); });
			}, edits);
			add("mesh.select_mirror", "Select Mirror", "Ctrl Shift M", [&editor] {
				Do(editor, "Select Mirror", {CheckSetting("X", true), CheckSetting("Y", false), CheckSetting("Z", false), CheckSetting("Extend", false)},
					[](PartsSelector& each, const Values& values) { each.Mirror({values.Is(0), values.Is(1), values.Is(2)}, values.Is(3)); });
			}, has);

			for (const auto& each : Similars)
			{
				add(each.id, each.text, "", [&editor, each] {
					std::vector<SelectSetting> settings;
					if (each.compares)
						settings.push_back(ChoiceSetting("Compare", "equal", {{"equal", "Equal"}, {"greater", "Greater"}, {"less", "Less"}}));
					if (each.measures)
						settings.push_back(NumberSetting("Threshold", 0.01, 0.0, 1.0, 0.01));
					Do(editor, "Select Similar", std::move(settings), [each](PartsSelector& selector, const Values& values) {
						selector.Similar(each.by, each.compares ? CompareOf(values.Text(0)) : Compare::Equal, each.measures ? values.Number(each.compares ? 1 : 0) : 0.0);
					});
				}, [&editor, edits, kind = KindOf(each.by)] { return edits() && editor.Parts()->Picks(kind) && editor.Parts()->Count(kind) > 0; });
			}
			add("mesh.select_similar", "Select Similar", "Shift G", [&editor] { editor.window.popup(SimilarMenu(editor.Parts()->Kinds())); }, [&editor, has] { return has() && editor.window.popup != nullptr; });

			const auto hide = [&editor](bool unselected) {
				editor.Start(std::make_unique<SettingsOperation>("Hide Selected", std::vector{CheckSetting("Unselected", unselected)}, [](Stage& stage, const Values& values) {
					const auto links = stage.editor.EditMeshOf();
					const auto mesh = stage.Mesh();
					if (!links || !mesh || !stage.partsBefore)
						return;
					if (auto hidden = HideParts(*mesh, *links, *stage.partsBefore, values.Is(0)))
					{
						auto parts = *stage.partsBefore;
						parts.Follow(*hidden);
						stage.SetMesh(std::move(hidden), std::make_shared<const MeshParts>(std::move(parts)));
					}
				}));
			};
			add("mesh.hide", "Hide Selected", "H", [hide] { hide(false); }, has);
			add("mesh.hide_unselected", "Hide Unselected", "Shift H", [hide] { hide(true); }, edits);
			add("mesh.reveal", "Reveal Hidden", "Alt H", [&editor] {
				editor.Start(std::make_unique<SettingsOperation>("Reveal Hidden", std::vector{CheckSetting("Select", true)}, [](Stage& stage, const Values& values) {
					const auto mesh = stage.Mesh();
					if (!mesh || !stage.partsBefore)
						return;
					auto parts = *stage.partsBefore;
					if (auto shown = RevealParts(*mesh, parts, values.Is(0)))
						stage.SetMesh(std::move(shown), std::make_shared<const MeshParts>(std::move(parts)));
				}));
			}, edits);

			add("mesh.transfer_mode", "Transfer Mode", "Alt Q", [&editor] {
				const auto& at = editor.pointer;
				for (const auto& object : SelectableAt(editor, *at.view, at.view->camera, at.x, at.y))
				{
					if (!std::holds_alternative<MeshPtr>(object->shape))
						continue;
					if (object->id == editor.Editing())
						return;
					const auto tool = editor.tool;
					editor.Select(object->id, false);
					editor.SetMode(Mode::Edit);
					editor.tool = tool;
					return;
				}
			}, [&editor, edits] { return edits() && editor.view && editor.pointer.view == editor.view; });
		}

		void AddObjectSelecting(Editor& editor)
		{
			const auto add = [&](const char* start, const std::vector<Choice>& choices, const char* name, const char* label) {
				for (const auto& choice : choices)
				{
					editor.commands.Add({start + choice.value, choice.text, ObjectPlace, {}, {}, [&editor, &choices, by = choice.value, name, label] {
						editor.Start(std::make_unique<SettingsOperation>(name, std::vector{ChoiceSetting(label, by, choices), CheckSetting("Extend", false)},
							[](Stage& stage, const Values& values) { SelectAlike(stage, values.Text(0), values.Is(1)); }));
					}, [&editor, by = choice.value] { return CanGroup(editor, by); }});
				}
			};
			add("select.grouped_", Groupings(), "Select Grouped", "Type");
			add("select.linked_", Links(), "Select Linked", "Type");
			editor.commands.Add({"select.grouped", "Select Grouped", ObjectPlace, ParseKeys("Shift G"), {}, [&editor] { editor.window.popup(AlikeMenu("select.grouped_", Groupings())); },
				[&editor] { return editor.mode == Mode::Object && editor.Active() && editor.window.popup; }});
		}
	}

	void AddSelecting(Editor& editor)
	{
		const auto state = std::make_shared<State>();
		editor.click = [&editor, state](const Pointer& at, const Camera& camera) {
			if (editor.mode == Mode::Object)
				ClickObject(editor, at, camera);
			else if (editor.mode == Mode::Edit)
				ClickPart(editor, *state, at, camera);
		};
		const auto selects = [&editor] { return editor.mode == Mode::Object || (editor.mode == Mode::Edit && editor.Parts()); };
		editor.toolDrags["tool.select_box"] = [selects](const Pointer&) -> OperationPtr { return selects() ? std::make_unique<BoxSelectOperation>() : nullptr; };
		editor.rightDrag = [selects](const Pointer&) -> OperationPtr { return selects() ? std::make_unique<LassoSelectOperation>() : nullptr; };

		const auto inView = [&editor, selects] { return selects() && editor.view && editor.pointer.view; };
		const auto add = [&](const char* id, const char* text, const char* keys, std::function<OperationPtr()> make) {
			editor.commands.Add({id, text, "3D View", ParseKeys(keys), {}, [&editor, make = std::move(make)] { editor.Start(make()); }, inView});
		};
		add("select.box", "Box Select", "B", [] { return std::make_unique<BoxSelectOperation>(true); });
		add("select.circle", "Circle Select", "C", [state] { return std::make_unique<CircleSelectOperation>(state->radius); });
		add("select.lasso_set", "Set", "", [] { return std::make_unique<LassoSelectOperation>(SelectHow::Set); });
		add("select.lasso_add", "Extend", "", [] { return std::make_unique<LassoSelectOperation>(SelectHow::Add); });
		add("select.lasso_remove", "Subtract", "", [] { return std::make_unique<LassoSelectOperation>(SelectHow::Remove); });
		AddMeshSelecting(editor);
		AddObjectSelecting(editor);
	}

	Menu SelectMenu(Mode mode)
	{
		const auto run = [](const char* command) { return MenuItem{command, {}, {}}; };
		const auto sub = [](const char* text, Menu items) { return MenuItem{{}, text, std::move(items)}; };
		const MenuItem line{};
		const auto lasso = sub("Lasso Select", {run("select.lasso_set"), run("select.lasso_add"), run("select.lasso_remove")});
		if (mode == Mode::Object)
		{
			return {run("select.all"), run("select.none"), run("select.invert"), line, run("select.box"), run("select.circle"), lasso, line,
				sub("Select Grouped", AlikeMenu("select.grouped_", Groupings())), sub("Select Linked", AlikeMenu("select.linked_", Links()))};
		}
		return {run("mesh.select_all"), run("mesh.select_none"), run("mesh.select_invert"), line, run("select.box"), run("select.circle"), lasso, line, run("mesh.select_mirror"), run("mesh.select_random"), line,
			run("mesh.select_more"), run("mesh.select_less"), line, sub("Select Similar", SimilarMenu(7)),
			sub("Select All by Trait", {run("mesh.select_non_manifold"), run("mesh.select_loose"), run("mesh.select_interior"), run("mesh.select_by_sides")}),
			sub("Select Linked", {run("mesh.select_linked"), run("mesh.select_linked_flat")}),
			sub("Select Loops", {run("mesh.select_loops"), run("mesh.select_rings"), line, run("mesh.select_boundary")}), line, run("mesh.select_sharp")};
	}
}
