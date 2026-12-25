#include "editor_qt/logic/menus.h"

#include <functional>
#include <map>

#include "editor/files.h"
#include "editor_qt/logic/edge_operations.h"
#include "editor_qt/logic/select.h"

#include <algorithm>

namespace gmx::editor
{
	namespace
	{
		MenuItem Run(const char* command)
		{
			return {command, {}, {}};
		}

		MenuItem Sub(const char* text, Menu items)
		{
			return {{}, text, std::move(items)};
		}

		const MenuItem Line{};

		Menu Viewpoints()
		{
			return {Run("view.front"), Run("view.back"), Line, Run("view.right"), Run("view.left"), Line, Run("view.top"), Run("view.bottom")};
		}

		Menu Navigation()
		{
			return {Run("view.orbit_left"), Run("view.orbit_right"), Run("view.orbit_up"), Run("view.orbit_down"), Run("view.orbit_opposite"), Line,
				Run("view.pan_left"), Run("view.pan_right"), Run("view.pan_up"), Run("view.pan_down"), Line, Run("view.zoom_in"), Run("view.zoom_out"), Line,
				Run("view.walk")};
		}
	}

	namespace
	{
		/// By name, and the folder too where two have the same one
		Menu Recent(const Editor& editor)
		{
			Menu items;
			for (const auto& path : editor.recent)
			{
				const auto name = path.filename();
				const bool twice = std::ranges::count(editor.recent, name, [](const auto& other) { return other.filename(); }) > 1;
				items.push_back({{}, TextOf(twice ? path.parent_path().filename() / name : name), {}, [open = editor.window.openRecent, path] { open(path); }});
			}
			return items;
		}
	}

	Menu AddMenu(Mode mode)
	{
		const Menu shapes{Run("add.plane"), Run("add.box"), Run("add.wedge"), Run("add.cylinder"), Run("add.spike"), Run("add.sphere"), Run("add.arch"), Run("add.torus"), Run("add.stairs")};
		if (mode != Mode::Object)
			return shapes;
		return {Sub("Mesh", shapes), Run("add.curve"), Run("add.heightmap"), Run("add.heightmap_image"), Run("add.entity")};
	}

	Menu PlayMenu()
	{
		return {Run("play.at_camera"), Run("play.fast"), Line, Run("map.compile")};
	}

	Menu ApplyMenu()
	{
		return {Run("apply.location"), Run("apply.rotation"), Run("apply.scale"), Line, Run("apply.all"), Run("apply.rotation_scale")};
	}

	Menu AreaMenu()
	{
		return {Run("area.split_horizontal"), Run("area.split_vertical"), Line, Run("area.to_window"), Run("area.maximize"), Run("area.close")};
	}

	Menu WindowMenus(const Editor& editor)
	{
		return {
			Sub("File", {Run("file.new"), Run("file.open"), Sub("Open Recent", Recent(editor)), Line, Run("file.save"), Run("file.save_as"), Line, Run("file.quit")}),
			Sub("Edit", {Run("edit.undo"), Run("edit.redo"), Line, Run("edit.cut"), Run("edit.copy"), Run("edit.paste"), Line, Run("object.duplicate"), Run("object.delete"), Line,
						 Run("object.group"), Run("object.ungroup"), Line, Run("edit.preferences")}),
			Sub("Map", {Run("snap.toggle"), Run("grid.smaller"), Run("grid.bigger"), Run("texture.lock"), Line, Run("map.entity_report"), Run("map.check"), Run("map.information"),
						Run("map.go_to"), Line, Run("map.properties"), Line, Run("map.compile"), Run("map.play")}),
			Sub("View", {Run("view.toolbar"), Run("view.sidebar"), Line, Run("view.frame_selected"), Run("view.frame_all"), Run("view.center_cursor"), Line, Run("view.quad")}),
			Sub("Window", {Run("window.new"), Run("window.fullscreen"), Line, Run("window.next_layout"), Run("window.previous_layout"), Run("window.reset_layout")}),
			Sub("Help", {Run("help.about_qt")}),
		};
	}

	Menu ViewMenus(Mode mode, bool terrain)
	{
		const auto view = Sub("View", {Run("view.toolbar"), Run("view.sidebar"), Line, Run("view.frame_selected"), Run("view.frame_all"), Run("view.center_cursor"), Run("view.perspective"), Line,
			Sub("Viewpoint", Viewpoints()), Sub("Navigation", Navigation()), Line, Run("view.quad"), Sub("Area", AreaMenu())});
		if (mode == Mode::Object)
		{
			return {
				view,
				Sub("Select", SelectMenu(mode)),
				Sub("Add", AddMenu(mode)),
				Sub("Object", ObjectMenu(mode)),
				Sub("Entity", {Run("entity.tie"), Run("entity.to_world")}),
			};
		}
		if (terrain)
			return {view, Sub("Sculpt", ObjectMenu(mode, terrain))};
		if (mode == Mode::Sculpt)
			return {view, Sub("Sculpt", ObjectMenu(mode)), Sub("Mask", {Run("sculpt.mask_invert"), Run("sculpt.mask_clear")})};
		return {
			view,
			Sub("Select", SelectMenu(mode)),
			Sub("Add", AddMenu(mode)),
			Sub("Mesh", {Sub("Transform", {Run("object.move"), Run("object.rotate"), Run("object.scale"), Run("object.mirror")}), Run("mesh.duplicate"), Run("mesh.extrude"), Line,
						 Sub("Merge", MergeMenu()), Run("mesh.split"), Sub("Separate", SeparateMenu()), Run("mesh.knife"), Line,
						 Sub("Normals", {Run("mesh.flip"), Run("mesh.recalculate"), Run("mesh.recalculate_inside")}), Sub("Shading", {Run("mesh.shade_smooth"), Run("mesh.shade_auto"), Run("mesh.shade_flat")}), Line,
						 Run("mesh.reveal"), Run("mesh.hide"), Run("mesh.hide_unselected"), Line,
						 Sub("Clean Up", {Run("mesh.delete_loose"), Run("mesh.merge_distance"), Run("mesh.dissolve_limited"), Run("mesh.dissolve_degenerate")}), Sub("Delete", DeleteMenu())}),
			Sub("Vertex", {Run("mesh.extrude_vertices"), Run("mesh.bevel_vertices"), Line, Run("mesh.make_face"), Run("mesh.connect"), Line, Run("mesh.rip"), Line, Run("mesh.vertex_slide")}),
			Sub("Edge", {Run("mesh.extrude_edges"), Run("mesh.bevel_edges"), Run("mesh.bridge"), Line, Run("mesh.subdivide"), Line, Run("mesh.rotate_edge"), Run("mesh.rotate_edge_back"), Line,
						 Run("mesh.edge_slide"), Run("mesh.loop_cut")}),
			Sub("Face", ObjectMenu(mode)),
			Sub("UV", UnwrapMenu()),
		};
	}

	Menu ObjectMenu(Mode mode, bool terrain)
	{
		if (terrain)
		{
			return {Run("tool.ground_raise"), Run("tool.ground_smooth"), Run("tool.ground_flatten"), Run("tool.ground_ramp"), Run("tool.ground_erode"), Line, Run("tool.ground_paint"), Run("tool.ground_holes"), Line,
				Run("ground.radius"), Run("ground.strength")};
		}
		if (mode == Mode::Edit)
		{
			return {Run("mesh.extrude"), Run("mesh.extrude_normals"), Run("mesh.extrude_individual"), Line, Run("mesh.inset"), Run("mesh.poke"), Run("mesh.triangulate"), Run("mesh.to_quads"),
				Run("mesh.solidify"), Line, Run("mesh.fill"), Run("mesh.grid_fill"), Line, Run("mesh.shade_smooth"), Run("mesh.shade_flat"), Line, Run("mesh.flip")};
		}
		if (mode == Mode::Sculpt)
			return {Run("sculpt.radius"), Run("sculpt.strength"), Line, Run("sculpt.front_faces"), Line, Run("sculpt.subdivide")};
		return {Sub("Transform", {Run("object.move"), Run("object.rotate"), Run("object.scale"), Run("object.mirror")}), Sub("Apply", ApplyMenu()), Line, Run("object.duplicate"), Run("object.join"), Run("object.rename"), Line,
			Run("edit.copy"), Run("edit.paste"), Line, Run("object.group"), Run("object.ungroup"), Line,
			Sub("Show/Hide", {Run("object.show_hidden"), Run("object.hide"), Run("object.hide_unselected")}), Line, Run("object.delete")};
	}

	std::vector<std::vector<std::string>> Tools(Mode mode, bool terrain)
	{
		if (mode == Mode::Object)
		{
			return {{"tool.select_box", "tool.tweak"}, {"tool.move", "tool.rotate", "tool.scale"}, {"tool.block", "tool.clip", "tool.curve", "tool.entity"},
				{"tool.material", "tool.measure"}};
		}
		if (terrain)
			return {{"tool.ground_raise", "tool.ground_smooth", "tool.ground_flatten", "tool.ground_ramp", "tool.ground_erode"}, {"tool.ground_paint", "tool.ground_holes"}};
		if (mode == Mode::Sculpt)
		{
			return {{"tool.brush_draw", "tool.brush_clay_strips", "tool.brush_inflate", "tool.brush_crease"}, {"tool.brush_smooth", "tool.brush_flatten"}, {"tool.brush_grab"},
				{"tool.brush_mask"}};
		}
		return {{"tool.select_box", "tool.tweak"}, {"tool.move", "tool.rotate", "tool.scale"}, {"tool.block", "tool.clip"},
			{"tool.extrude", "tool.inset", "tool.bevel", "tool.loop_cut", "tool.knife", "tool.poly_build", "tool.edge_slide"}, {"tool.material", "tool.measure"}};
	}

	Menu ModeMenu()
	{
		return {Run("mode.object"), Run("mode.edit"), Run("mode.sculpt")};
	}

	std::vector<std::vector<std::string>> TopBar()
	{
		return {{"file.open", "file.save"}, {"edit.undo", "edit.redo"}, {"edit.cut", "edit.copy", "edit.paste"}, {"object.group", "object.ungroup"},
			{"object.hide", "object.hide_unselected", "object.show_hidden"}, {"snap.toggle", "grid.smaller", "grid.bigger"}, {"texture.lock"}};
	}

	ToolMouse MouseOf(const std::string& tool)
	{
		static const std::map<std::string, ToolMouse, std::less<>> all{
			{"tool.block", {"Draw", {}, {}, {}}},
			{"tool.clip", {"Clip", {}, {}, {}}},
			{"tool.entity", {"Place", {}, {}, {}}},
			{"tool.material", {"Paint", "Pick", "Shift", "Whole Object"}},
			{"tool.measure", {"Measure", {}, {}, {}}},
			{"tool.extrude", {"Extrude", {}, {}, {}}},
			{"tool.inset", {"Inset", {}, {}, {}}},
			{"tool.bevel", {"Bevel", {}, {}, {}}},
			{"tool.loop_cut", {"Loop Cut", {}, {}, {}}},
			{"tool.knife", {"Cut", {}, {}, {}}},
			{"tool.edge_slide", {"Slide", {}, {}, {}}},
			{"tool.poly_build", {"Build", {}, {}, {}}},
		};
		const auto found = all.find(tool);
		return found != all.end() ? found->second : ToolMouse{};
	}

	std::string InMode(const std::string& command, Mode mode)
	{
		static const std::map<std::string, std::string, std::less<>> all{{"object.hide", "mesh.hide"}, {"object.hide_unselected", "mesh.hide_unselected"}, {"object.show_hidden", "mesh.reveal"}};
		const auto found = mode == Mode::Edit ? all.find(command) : all.end();
		return found != all.end() ? found->second : command;
	}

	std::string CommandOf(const std::string& tool)
	{
		static const std::map<std::string, std::string, std::less<>> all{{"tool.move", "object.move"}, {"tool.rotate", "object.rotate"}, {"tool.scale", "object.scale"}, {"tool.extrude", "mesh.extrude"},
			{"tool.inset", "mesh.inset"}, {"tool.bevel", "mesh.bevel_edges"}, {"tool.loop_cut", "mesh.loop_cut"}, {"tool.knife", "mesh.knife"}, {"tool.edge_slide", "mesh.edge_slide"}};
		const auto found = all.find(tool);
		return found != all.end() ? found->second : std::string();
	}
}
