#include "editor_qt/logic/editor.h"

#include "editor_qt/logic/face_operations.h"
#include "editor_qt/logic/navigate.h"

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
		// Edit Mode has its own of these, for parts of the mesh
		auto objectMode = [this] { return mode == Mode::Object; };
		auto selected = [this] { return mode == Mode::Object && !selection.Empty(); };
		constexpr auto* window_ = "Window";
		constexpr auto* objects = "Object Mode";

		add("file.new", "New", window_, "Ctrl N", "", [this] { window.newMap(); }, Has(window.newMap));
		add("file.open", "Open...", window_, "Ctrl O", "open", [this] { window.open(); }, Has(window.open));
		add("file.save", "Save", window_, "Ctrl S", "save", [this] { window.save(); }, Has(window.save));
		add("file.save_as", "Save As...", window_, "Ctrl Shift S", "", [this] { window.saveAs(); }, Has(window.saveAs));
		add("file.quit", "Quit", window_, "Ctrl Q", "", [this] { window.quit(); }, Has(window.quit));
		add("edit.undo", "Undo", window_, "Ctrl Z", "undo", [this] { Undo(false); }, [this] { return CanUndo(false); }, nullptr, true);
		add("edit.redo", "Redo", window_, "Ctrl Shift Z", "redo", [this] { Undo(true); }, [this] { return CanUndo(true); }, nullptr, true);
		add("edit.cut", "Cut", window_, "Ctrl X", "cut", [this] { Copy(); Delete("Cut"); }, selected);
		add("edit.copy", "Copy", window_, "Ctrl C", "copy", [this] { Copy(); }, selected);
		add("edit.paste", "Paste", window_, "Ctrl V", "paste", [this] { Paste(); }, [this] { return mode == Mode::Object && !clipboard_.empty(); });
		add("edit.preferences", "Preferences...", window_, "Ctrl ,", "", [this] { window.preferences(); }, Has(window.preferences));
		add("help.about_qt", "About Qt", window_, "", "", [this] { window.aboutQt(); }, Has(window.aboutQt));
		AddUnusable(window_, {
			{"map.properties", "Map Properties...", ""},
			{"map.information", "Show Information", ""},
			{"map.check", "Check for Problems", ""},
			{"map.entity_report", "Entity Report...", ""},
			{"map.go_to", "Go to Coordinates...", ""},
		});
		add("map.play", "Play", window_, "F9", "play", [this] { window.play(); }, Has(window.play));
		add("map.compile", "Compile", window_, "Ctrl F9", "", [this] { window.compile(); }, Has(window.compile));
		add("play.at_camera", "At Camera", window_, "", "", [this] { window.playAtCamera(!window.playsAtCamera()); }, Has(window.play), [this] { return window.playsAtCamera && window.playsAtCamera(); });
		add("play.fast", "Fast Compile", window_, "", "", [this] { window.compileFast(!window.compilesFast()); }, Has(window.play), [this] { return window.compilesFast && window.compilesFast(); });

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

		add("select.all", "All", objects, "A", "", [this] { SelectAll(false); }, objectMode);
		add("select.none", "None", objects, "Alt A", "", [this] { Select({}, false); }, objectMode);
		add("select.invert", "Invert", objects, "Ctrl I", "", [this] { SelectAll(true); }, objectMode);

		add("object.group", "Group", objects, "Ctrl G", "group", [this] { Group(); }, selected);
		add("object.ungroup", "Ungroup", objects, "Ctrl U", "ungroup", [this] { Ungroup(); }, [this] {
			return mode == Mode::Object && std::ranges::any_of(selection.Ids(), [this](Id id) {
				const auto& object = Map().Objects().Find(id);
				return object && (IsFolder(*object) || object->folder);
			});
		});
		add("object.hide", "Hide Selected", objects, "H", "hide", [this] {
			ChangeEach("Hide Selected", [this](const Object& object) { return !object.hidden && selection.Has(object.id); }, [](Object& object) { object.hidden = true; });
			Select({}, false);
		}, selected);
		add("object.hide_unselected", "Hide Unselected", objects, "Shift H", "hide_unselected", [this] {
			SelectedFolders();
			ChangeEach("Hide Unselected", [this](const Object& object) { return !object.hidden && !IsFolder(object) && !IsSelected(object); }, [](Object& object) { object.hidden = true; });
		}, selected);
		add("object.show_hidden", "Show Hidden Objects", objects, "Alt H", "eye", [this] {
			ChangeEach("Show Hidden Objects", [](const Object& object) { return object.hidden; }, [](Object& object) { object.hidden = false; });
		}, objectMode);
		add("object.delete", "Delete", objects, "X, Delete", "", [this] { Delete("Delete"); }, selected);
		auto active = [this] { return Active() != nullptr; };
		add("object.rename", "Rename", window_, "F2", "", [this] { window.rename(); }, [this, active] { return window.rename && active(); });
		add("outliner.show_active", "Show Active", "Outliner", "Numpad .", "", [this] { window.showActive(); }, [this, active] { return window.showActive && active(); });
		AddUnusable(objects, {
			{"add.curve", "Curve", ""},
		});

		auto isMesh = [this] { return Active() && std::holds_alternative<MeshPtr>(Active()->shape); };
		add("mode.edit", "Edit Mode", objects, "Tab", "mesh", [this] { SetMode(Mode::Edit); }, isMesh, [this] { return mode == Mode::Edit; });
		add("mode.object", "Object Mode", "Mesh", "Tab", "object", [this] { SetMode(Mode::Object); }, nullptr, objectMode);

		struct Tool
		{
			const char* id;
			const char* text;
			const char* icon;
			bool made = false;
			const char* keys = "";
		};
		for (const auto& each : {Tool{"tool.select_box", "Select Box", "select_box", true, "W, Shift S"}, Tool{"tool.tweak", "Tweak", "cursor", true}, Tool{"tool.move", "Move", "move", true},
				 Tool{"tool.rotate", "Rotate", "rotate", true}, Tool{"tool.scale", "Scale", "scale", true}, Tool{"tool.block", "Block Tool", "box", true, "Shift B"},
				 Tool{"tool.clip", "Clipping Tool", "clip", true, "Shift X"}, Tool{"tool.curve", "Curve", "curve"}, Tool{"tool.entity", "Entity Tool", "entity", true, "Shift E"},
				 Tool{"tool.material", "Texture Application", "paint", true, "Shift T"}, Tool{"tool.measure", "Measure", "measure", true, "Shift M"},
				 Tool{"tool.extrude", "Extrude Region", "extrude", true}, Tool{"tool.inset", "Inset Faces", "inset", true}, Tool{"tool.bevel", "Bevel", "bevel", true},
				 Tool{"tool.loop_cut", "Loop Cut", "loop_cut"}, Tool{"tool.knife", "Knife", "knife"}, Tool{"tool.poly_build", "Poly Build", "poly_build"},
				 Tool{"tool.edge_slide", "Edge Slide", "edge_slide"}})
		{
			add(each.id, each.text, window_, each.keys, each.icon, each.made ? std::function<void()>([this, id = each.id] { tool = id; Tell(What::Tools); }) : nullptr, nullptr,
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
		// the header covers a strip at the top
		auto frame = [this](Camera& at, const Box& box) {
			constexpr double header = 34.0;
			at.Frame(box, view->width, view->height);
			at.distance *= view->height / std::max(view->height - 2.0 * header, view->height * 0.5);
		};
		add("view.frame_all", "Frame All", "Home", "", camera([frame, this](Camera& at) { frame(at, map_.places->Bounds()); }));
		commands.Add({"view.frame_selected", "Frame Selected", place, ParseKeys("Numpad ."), {}, camera([frame, selected](Camera& at) {
			frame(at, selected());
		}), [this] { return view && !selection.Empty(); }});
		add("view.center_cursor", "Center View to Cursor", "Alt Home", "", camera([this](Camera& at) { at.target = cursor; }));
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
		auto turned = [this, camera](double x, double y) {
			return camera([=, this](Camera& at) {
				constexpr double turn = 15.0 / 0.4;
				ReachMiddle(*this, *view);
				const auto was = at;
				at.Turn(x * turn, y * turn);
				at.target.z += LiftOut(*this, was, at);
			});
		};
		add("view.orbit_left", "Orbit Left", "Numpad 4", "", turned(1.0, 0.0), nullptr, true);
		add("view.orbit_right", "Orbit Right", "Numpad 6", "", turned(-1.0, 0.0), nullptr, true);
		add("view.orbit_up", "Orbit Up", "Numpad 8", "", turned(0.0, 1.0), nullptr, true);
		add("view.orbit_down", "Orbit Down", "Numpad 2", "", turned(0.0, -1.0), nullptr, true);
		add("view.orbit_opposite", "Orbit Opposite", "Numpad 9", "", camera([](Camera& at) { at.yaw = at.yaw > 0.0 ? at.yaw - 180.0 : at.yaw + 180.0; }));
		auto panned = [this, camera](double x, double y) {
			return camera([=, this](Camera& at) {
				constexpr double pan = 32.0;
				ReachAt(*this, *view, 0.0, 0.0);
				const auto was = at;
				at.Pan(x * pan, y * pan, view->height);
				at.target.z += LiftOut(*this, was, at);
			}, false);
		};
		add("view.pan_left", "Pan Left", "Ctrl Numpad 4", "", panned(1.0, 0.0), nullptr, true);
		add("view.pan_right", "Pan Right", "Ctrl Numpad 6", "", panned(-1.0, 0.0), nullptr, true);
		add("view.pan_up", "Pan Up", "Ctrl Numpad 8", "", panned(0.0, 1.0), nullptr, true);
		add("view.pan_down", "Pan Down", "Ctrl Numpad 2", "", panned(0.0, -1.0), nullptr, true);
		add("view.zoom_in", "Zoom In", "Numpad +", "", camera([this](Camera&) { ZoomAt(*this, *view, 1.0 / 1.2, 0.0, 0.0); }, false), nullptr, true);
		add("view.zoom_out", "Zoom Out", "Numpad -", "", camera([this](Camera&) { ZoomAt(*this, *view, 1.2, 0.0, 0.0); }, false), nullptr, true);
		add("view.sidebar", "Sidebar", "N", "", [this] { view->sidebar = !view->sidebar; Tell(What::View); }, [this] { return view && view->sidebar; });
		commands.Add({"view.toolbar", "Toolbar", place, ParseKeys("T"), {}, [this] { window.toolbar(); }, Has(window.toolbar), [this] { return window.hasToolbar && window.hasToolbar(); }});
		commands.Add({"view.quad", "Toggle Quad View", place, ParseKeys("Ctrl Alt Q"), {}, [this] { window.quadView(); }, [this] { return view && window.quadView; }});
		commands.Add({"view.walk", "Walk Navigation", place, ParseKeys("Shift `"), "walk", [this] { window.fly(); }, [this] { return view && window.fly; }});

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
			commands.Add({each.id, each.text, place, ParseKeys(each.keys), each.icon, [this, which] { SetSelectMode(static_cast<PartKind>(which)); },
				[this] { return mode == Mode::Edit; }, [this, which] { return selectMode == which || (selectAlso & MeshParts::Bit(static_cast<PartKind>(which))); }});
			// each with Ctrl and Shift held, on its button too
			commands.Add({std::string(each.id) + "_expand", std::string(each.text) + " Expand", place, ParseKeys(std::string("Ctrl ") + each.keys), {}, [this, which] { SetSelectMode(static_cast<PartKind>(which), true); },
				[this] { return mode == Mode::Edit; }});
			commands.Add({std::string(each.id) + "_extend", std::string(each.text) + " Extend", place, ParseKeys(std::string("Shift ") + each.keys), {}, [this, which] { ToggleSelectMode(static_cast<PartKind>(which)); },
				[this] { return mode == Mode::Edit; }});
			++which;
		}
		commands.Add({"mesh.xray", "Toggle X-Ray", "3D View", ParseKeys("Alt Z"), "xray", [this] { xray = !xray; Tell(What::View); }, nullptr, [this] { return xray; }});
		auto pick = [&](const char* id, const char* text, const char* keys, std::function<void(MeshParts&, const hammermesh::MeshData&)> fn) {
			commands.Add({id, text, place, ParseKeys(keys), {}, [this, fn = std::move(fn)] {
				auto parts = *parts_;
				fn(parts, *EditedMesh());
				SetParts(std::move(parts));
			}, [this] { return parts_ != nullptr; }});
		};
		pick("mesh.select_all", "All", "A", [](MeshParts& parts, const hammermesh::MeshData& mesh) { parts.SetAll(mesh, true); });
		pick("mesh.select_none", "None", "Alt A", [](MeshParts& parts, const hammermesh::MeshData& mesh) { parts.SetAll(mesh, false); });
		pick("mesh.select_invert", "Invert", "Ctrl I", [](MeshParts& parts, const hammermesh::MeshData& mesh) { parts.Invert(mesh); });
		AddFaceCommands(*this);
	}
}
