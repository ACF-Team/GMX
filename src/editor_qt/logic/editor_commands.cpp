#include "editor_qt/logic/editor.h"

#include <algorithm>
#include <cmath>

namespace gmx::editor
{
	namespace
	{
		// a hook the window may not have filled in
		template <class... Args>
		std::function<bool()> Has(const std::function<void(Args...)>& hook)
		{
			return [&hook] { return hook != nullptr; };
		}
	}

	void Editor::AddUnusable(const char* place, std::initializer_list<std::array<const char*, 3>> added)
	{
		for (const auto& [id, text, keys] : added)
			commands.Add({id, text, place, ParseKeys(keys), {}, nullptr});
	}

	void Editor::AddCommands()
	{
		auto add = [&](const char* id, const char* text, const char* place, const char* keys, const char* icon, std::function<void()> run,
					   std::function<bool()> canRun = nullptr, std::function<bool()> isOn = nullptr, bool repeats = false) {
			commands.Add({id, text, place, ParseKeys(keys), icon, std::move(run), std::move(canRun), std::move(isOn), repeats});
		};
		auto selected = [this] { return !selection.Empty(); };
		constexpr auto* window_ = "Window";
		constexpr auto* objects = "Object Mode";

		add("file.new", "New", window_, "Ctrl N", "", [this] { window.newMap(); }, Has(window.newMap));
		add("file.open", "Open...", window_, "Ctrl O", "open", [this] { window.open(); }, Has(window.open));
		add("file.save", "Save", window_, "Ctrl S", "save", [this] { window.save(); }, Has(window.save));
		add("file.save_as", "Save As...", window_, "Ctrl Shift S", "", [this] { window.saveAs(); }, Has(window.saveAs));
		add("file.quit", "Quit", window_, "Ctrl Q", "", [this] { window.quit(); }, Has(window.quit));
		add("edit.undo", "Undo", window_, "Ctrl Z", "undo", [this] { Map().Undo(); }, [this] { return Map().NextUndo() != nullptr; }, nullptr, true);
		add("edit.redo", "Redo", window_, "Ctrl Shift Z", "redo", [this] { Map().Redo(); }, [this] { return Map().NextRedo() != nullptr; }, nullptr, true);
		add("edit.cut", "Cut", window_, "Ctrl X", "cut", [this] { Copy(); Delete("Cut"); }, selected);
		add("edit.copy", "Copy", window_, "Ctrl C", "copy", [this] { Copy(); }, selected);
		add("edit.paste", "Paste", window_, "Ctrl V", "paste", [this] { Paste(); }, [this] { return !clipboard_.empty(); });
		add("edit.preferences", "Preferences...", window_, "Ctrl ,", "", [this] { window.preferences(); }, Has(window.preferences));
		add("help.about_qt", "About Qt", window_, "", "", [this] { window.aboutQt(); }, Has(window.aboutQt));
		AddUnusable(window_, {
			{"map.properties", "Map Properties...", ""},
			{"map.information", "Show Information", ""},
			{"map.check", "Check for Problems", ""},
			{"map.entity_report", "Entity Report...", ""},
			{"map.go_to", "Go to Coordinates...", ""},
		});
		add("map.play", "Play", window_, "", "play", [this] { window.play(); }, Has(window.play));

		add("window.new", "New Window", window_, "", "", [this] { window.newWindow(); }, Has(window.newWindow));
		add("window.fullscreen", "Toggle Window Fullscreen", window_, "", "", [this] { window.fullscreen(); }, Has(window.fullscreen));
		add("window.next_layout", "Next Workspace", window_, "Ctrl Page Down", "", [this] { window.layout(1); }, Has(window.layout));
		add("window.previous_layout", "Previous Workspace", window_, "Ctrl Page Up", "", [this] { window.layout(-1); }, Has(window.layout));
		add("window.reset_layout", "Reset Workspace", window_, "", "", [this] { window.resetLayout(); }, Has(window.resetLayout));
		add("area.split_vertical", "Vertical Split", window_, "", "", [this] { window.splitArea(true); }, Has(window.splitArea));
		add("area.split_horizontal", "Horizontal Split", window_, "", "", [this] { window.splitArea(false); }, Has(window.splitArea));
		add("area.maximize", "Toggle Maximize Area", window_, "Ctrl Space", "", [this] { window.maximizeArea(); }, Has(window.maximizeArea));
		add("area.to_window", "Duplicate Area into New Window", window_, "", "", [this] { window.areaToWindow(); }, Has(window.areaToWindow));
		add("area.close", "Close Area", window_, "", "", [this] { window.closeArea(); }, Has(window.closeArea));

		add("snap.toggle", "Snap to Grid", window_, "Shift Tab", "magnet", [this] { snap = !snap; Tell(What::Tools); }, nullptr, [this] { return snap; });
		add("grid.smaller", "Smaller Grid", window_, "[", "grid_smaller", [this] { SetGrid(std::exp2(std::ceil(std::log2(grid)) - 1.0)); }, nullptr, nullptr, true);
		add("grid.bigger", "Bigger Grid", window_, "]", "grid_bigger", [this] { SetGrid(std::exp2(std::floor(std::log2(grid)) + 1.0)); }, nullptr, nullptr, true);
		add("texture.lock", "Texture Lock", window_, "Shift L", "lock", [this] { textureLock = !textureLock; Tell(What::Tools); }, nullptr, [this] { return textureLock; });

		auto objectMode = [this] { return mode == Mode::Object; };
		auto selectAll = [this](bool invert) {
			std::unordered_set<Id> ids;
			ids.reserve(ObjectCount());
			std::unordered_map<Id, bool> folders;
			Map().Objects().ForEach([&](const ObjectPtr& object) {
				if (IsFolder(*object) || object->hidden || (invert && selection.Has(object->id)))
					return;
				auto [folder, added] = folders.try_emplace(object->folder, false);
				if (added)
					folder->second = IsHidden(*object);
				if (!folder->second)
					ids.insert(object->id);
			});
			selection.Set(std::move(ids));
			Tell(What::Selection);
		};
		add("select.all", "All", objects, "A", "", [=] { selectAll(false); }, objectMode);
		add("select.none", "None", objects, "Alt A", "", [this] { Select({}, false); }, objectMode);
		add("select.invert", "Invert", objects, "Ctrl I", "", [=] { selectAll(true); }, objectMode);

		add("object.group", "Group", objects, "Ctrl G", "group", [this] { Group(); }, selected);
		add("object.ungroup", "Ungroup", objects, "Ctrl U", "ungroup", [this] { Ungroup(); }, [this] {
			return std::ranges::any_of(selection.Ids(), [this](Id id) {
				const auto& object = Map().Objects().Find(id);
				return object && (IsFolder(*object) || object->folder);
			});
		});
		add("object.hide", "Hide Selected", objects, "H", "hide", [this] {
			SetHidden("Hide Selected", [this](const Object& object) { return selection.Has(object.id); }, true);
			Select({}, false);
		}, selected);
		add("object.hide_unselected", "Hide Unselected", objects, "Shift H", "hide_unselected", [this] {
			SetHidden("Hide Unselected", [this](const Object& object) {
				if (IsFolder(object))
					return false;
				for (const auto* at = &object; at; at = at->folder ? Map().Objects().Find(at->folder).get() : nullptr)
				{
					if (selection.Has(at->id))
						return false;
				}
				return true;
			}, true);
		}, selected);
		add("object.show_hidden", "Show Hidden Objects", objects, "Alt H", "eye", [this] {
			SetHidden("Show Hidden Objects", [](const Object&) { return true; }, false);
		});
		add("object.delete", "Delete", objects, "X, Delete", "", [this] { Delete("Delete"); }, selected);
		auto active = [this] { return Active() != nullptr; };
		add("object.rename", "Rename", window_, "F2", "", [this] { window.rename(); }, [this, active] { return window.rename && active(); });
		add("outliner.show_active", "Show Active", "Outliner", "Numpad .", "", [this] { window.showActive(); }, [this, active] { return window.showActive && active(); });
		add("object.duplicate", "Duplicate Objects", objects, "Shift D", "", [this] { Duplicate(); }, selected);
		AddUnusable(objects, {
			{"object.move", "Move", "G"},
			{"object.rotate", "Rotate", "R"},
			{"object.scale", "Scale", "S"},
			{"object.join", "Join", "Ctrl J"},
			{"object.apply", "Apply", "Ctrl A"},
			{"entity.tie", "Tie to Entity", "Ctrl T"},
			{"entity.to_world", "Move to World", "Ctrl Shift W"},
			{"add.plane", "Plane", ""},
			{"add.cube", "Cube", ""},
			{"add.cylinder", "Cylinder", ""},
			{"add.curve", "Curve", ""},
			{"add.entity", "Entity", ""},
		});

		auto isMesh = [this] { return Active() && std::holds_alternative<MeshPtr>(Active()->shape); };
		auto setMode = [this](Mode to) {
			mode = to;
			tool = "tool.select_box";
			Tell(What::Tools);
		};
		add("mode.edit", "Edit Mode", objects, "Tab", "mesh", [=] { setMode(Mode::Edit); }, isMesh, [this] { return mode == Mode::Edit; });
		add("mode.object", "Object Mode", "Mesh", "Tab", "object", [=] { setMode(Mode::Object); }, nullptr, objectMode);

		struct Tool
		{
			const char* id;
			const char* text;
			const char* icon;
			bool made = false;
		};
		for (const auto& each : {Tool{"tool.select_box", "Select Box", "select_box", true}, Tool{"tool.tweak", "Tweak", "cursor", true}, Tool{"tool.move", "Move", "move"},
				 Tool{"tool.rotate", "Rotate", "rotate"}, Tool{"tool.scale", "Scale", "scale"}, Tool{"tool.block", "Block Tool", "box"},
				 Tool{"tool.clip", "Clipping Tool", "clip"}, Tool{"tool.curve", "Curve", "curve"}, Tool{"tool.entity", "Entity Tool", "entity"},
				 Tool{"tool.material", "Texture Application", "paint"}, Tool{"tool.measure", "Measure", "measure"},
				 Tool{"tool.extrude", "Extrude Region", "extrude"}, Tool{"tool.inset", "Inset Faces", "inset"}, Tool{"tool.bevel", "Bevel", "bevel"},
				 Tool{"tool.loop_cut", "Loop Cut", "loop_cut"}, Tool{"tool.knife", "Knife", "knife"}, Tool{"tool.poly_build", "Poly Build", "poly_build"},
				 Tool{"tool.edge_slide", "Edge Slide", "edge_slide"}})
		{
			add(each.id, each.text, window_, "", each.icon, each.made ? std::function<void()>([this, id = each.id] { tool = id; Tell(What::Tools); }) : nullptr, nullptr,
				[this, id = each.id] { return tool == id; });
		}
	}

	void Editor::AddViewCommands()
	{
		constexpr auto* place = "3D View";
		auto has = [this] { return view != nullptr; };
		auto add = [&](const char* id, const char* text, const char* keys, const char* icon, std::function<void()> run, std::function<bool()> isOn = nullptr, bool repeats = false) {
			commands.Add({id, text, place, ParseKeys(keys), icon, std::move(run), has, std::move(isOn), repeats});
		};
		auto camera = [this](std::function<void(Camera&)> fn, bool smooth = true) {
			return [this, fn = std::move(fn), smooth] {
				fn(view->camera);
				view->smooth = smooth;
				Tell(What::View);
			};
		};
		auto selected = [this] {
			Box box;
			for (auto id : selection.Ids())
			{
				box.Add(map_.places->BoundsOf(id));
				map_.tree->Inside(id, [&](const Object& object) { box.Add(map_.places->BoundsOf(object.id)); });
			}
			return box;
		};
		add("view.frame_all", "Frame All", "Home", "", camera([this](Camera& at) { at.Frame(map_.places->Bounds(), view->width, view->height); }));
		commands.Add({"view.frame_selected", "Frame Selected", place, ParseKeys("Numpad ."), {}, camera([this, selected](Camera& at) {
			at.Frame(selected(), view->width, view->height);
		}), [this] { return view && !selection.Empty(); }});
		struct SideKey
		{
			const char* id;
			const char* text;
			const char* keys;
			Viewpoint side;
		};
		for (const auto& each : {SideKey{"view.front", "Front", "Numpad 1", Viewpoint::Front}, SideKey{"view.back", "Back", "Ctrl Numpad 1", Viewpoint::Back},
				 SideKey{"view.right", "Right", "Numpad 3", Viewpoint::Right}, SideKey{"view.left", "Left", "Ctrl Numpad 3", Viewpoint::Left},
				 SideKey{"view.top", "Top", "Numpad 7", Viewpoint::Top}, SideKey{"view.bottom", "Bottom", "Ctrl Numpad 7", Viewpoint::Bottom}})
			add(each.id, each.text, each.keys, "", camera([side = each.side](Camera& at) { at.LookFrom(side); }));
		add("view.perspective", "Perspective/Orthographic", "Numpad 5", "perspective", camera([](Camera& at) {
			at.orthographic = !at.orthographic;
			at.cut.reset();
		}));
		constexpr double turn = 15.0 / 0.4;
		add("view.orbit_left", "Orbit Left", "Numpad 4", "", camera([=](Camera& at) { at.Turn(turn, 0.0); }), nullptr, true);
		add("view.orbit_right", "Orbit Right", "Numpad 6", "", camera([=](Camera& at) { at.Turn(-turn, 0.0); }), nullptr, true);
		add("view.orbit_up", "Orbit Up", "Numpad 8", "", camera([=](Camera& at) { at.Turn(0.0, turn); }), nullptr, true);
		add("view.orbit_down", "Orbit Down", "Numpad 2", "", camera([=](Camera& at) { at.Turn(0.0, -turn); }), nullptr, true);
		add("view.orbit_opposite", "Orbit Opposite", "Numpad 9", "", camera([](Camera& at) { at.yaw = at.yaw > 0.0 ? at.yaw - 180.0 : at.yaw + 180.0; }));
		constexpr double pan = 32.0;
		add("view.pan_left", "Pan Left", "Ctrl Numpad 4", "", camera([this](Camera& at) { at.Pan(pan, 0.0, view->height); }, false), nullptr, true);
		add("view.pan_right", "Pan Right", "Ctrl Numpad 6", "", camera([this](Camera& at) { at.Pan(-pan, 0.0, view->height); }, false), nullptr, true);
		add("view.pan_up", "Pan Up", "Ctrl Numpad 8", "", camera([this](Camera& at) { at.Pan(0.0, pan, view->height); }, false), nullptr, true);
		add("view.pan_down", "Pan Down", "Ctrl Numpad 2", "", camera([this](Camera& at) { at.Pan(0.0, -pan, view->height); }, false), nullptr, true);
		add("view.zoom_in", "Zoom In", "Numpad +", "", camera([](Camera& at) { at.Zoom(1.0 / 1.2, 0.0, 0.0, 1); }, false), nullptr, true);
		add("view.zoom_out", "Zoom Out", "Numpad -", "", camera([](Camera& at) { at.Zoom(1.2, 0.0, 0.0, 1); }, false), nullptr, true);
		add("view.sidebar", "Sidebar", "N", "", [this] { view->sidebar = !view->sidebar; Tell(What::View); }, [this] { return view && view->sidebar; });
		commands.Add({"view.toolbar", "Toolbar", place, ParseKeys("T"), {}, [this] { window.toolbar(); }, Has(window.toolbar)});
		commands.Add({"view.quad", "Toggle Quad View", place, ParseKeys("Ctrl Alt Q"), {}, [this] { window.quadView(); }, [this] { return view && window.quadView; }});
		commands.Add({"view.walk", "Walk Navigation", place, ParseKeys("Shift `"), "walk", nullptr});

		auto flag = [&](const char* id, const char* text, bool ViewState::*which) {
			add(id, text, "", "", [this, which] { view->*which = !(view->*which); Tell(What::View); }, [this, which] { return view && view->*which; });
		};
		flag("view.overlays", "Show Overlays", &ViewState::overlays);
		flag("view.grid", "Grid", &ViewState::grid);
		flag("view.axes", "Axes", &ViewState::axes);
		flag("view.text", "Text Info", &ViewState::text);
		struct ShadingKey
		{
			const char* id;
			const char* text;
			const char* icon;
			Shading shading;
		};
		for (const auto& each : {ShadingKey{"view.wireframe", "Wireframe", "wireframe", Shading::Wireframe}, ShadingKey{"view.solid", "Solid", "solid", Shading::Solid},
				 ShadingKey{"view.textured", "Textured", "textured", Shading::Textured}, ShadingKey{"view.lit", "Lit", "lit", Shading::Lit}})
			add(each.id, each.text, "", each.icon, [this, to = each.shading] { view->shading = to; Tell(What::View); }, [this, to = each.shading] { return view && view->shading == to; });
	}

	void Editor::AddMeshCommands()
	{
		constexpr auto* place = "Mesh";
		struct SelectMode
		{
			const char* id;
			const char* text;
			const char* keys;
			const char* icon;
		};
		int which = 0;
		for (const auto& each : {SelectMode{"mesh.vertices", "Vertex", "1", "vertices"}, SelectMode{"mesh.edges", "Edge", "2", "edges"}, SelectMode{"mesh.faces", "Face", "3", "faces"}})
		{
			commands.Add({each.id, each.text, place, ParseKeys(each.keys), each.icon, [this, which] { selectMode = which; Tell(What::Tools); },
				[this] { return mode == Mode::Edit; }, [this, which] { return selectMode == which; }});
			++which;
		}
		commands.Add({"mesh.xray", "Toggle X-Ray", place, ParseKeys("Alt Z"), "xray", nullptr});
		AddUnusable(place, {
			{"mesh.select_all", "All", "A"},
			{"mesh.select_none", "None", "Alt A"},
			{"mesh.select_invert", "Invert", "Ctrl I"},
			{"mesh.select_linked", "Select Linked", "Ctrl L"},
			{"mesh.select_more", "More", "Ctrl Numpad +"},
			{"mesh.select_less", "Less", "Ctrl Numpad -"},
			{"mesh.duplicate", "Duplicate", "Shift D"},
			{"mesh.delete", "Delete", "X, Delete"},
			{"mesh.merge", "Merge", "M"},
			{"mesh.split", "Split", "Y"},
			{"mesh.separate", "Separate", "P"},
			{"mesh.hide", "Hide Selected", "H"},
			{"mesh.hide_unselected", "Hide Unselected", "Shift H"},
			{"mesh.reveal", "Reveal Hidden", "Alt H"},
			{"mesh.extrude_vertices", "Extrude Vertices", ""},
			{"mesh.bevel_vertices", "Bevel Vertices", "Ctrl Shift B"},
			{"mesh.connect", "Connect Vertex Path", "J"},
			{"mesh.vertex_slide", "Slide Vertices", "Shift V"},
			{"mesh.extrude_edges", "Extrude Edges", ""},
			{"mesh.bevel_edges", "Bevel Edges", "Ctrl B"},
			{"mesh.loop_cut", "Loop Cut and Slide", "Ctrl R"},
			{"mesh.edge_slide", "Slide Edges", ""},
			{"mesh.extrude", "Extrude Faces", "E"},
			{"mesh.inset", "Inset Faces", "I"},
			{"mesh.fill", "Fill", "Alt F"},
			{"mesh.triangulate", "Triangulate Faces", "Ctrl T"},
			{"mesh.to_quads", "Triangles to Quads", "Alt J"},
			{"mesh.flip", "Flip", ""},
			{"mesh.knife", "Knife Topology Tool", "K"},
			{"uv.unwrap", "Unwrap", "U"},
			{"uv.cube", "Cube Projection", ""},
			{"uv.from_view", "Project from View", ""},
			{"uv.reset", "Reset UVs", ""},
		});
	}
}
