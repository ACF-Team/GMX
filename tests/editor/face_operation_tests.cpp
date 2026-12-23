#include "editor/bounds.h"
#include "editor_qt/logic/face_operations.h"
#include "editor_qt/logic/editor.h"
#include "editor_qt/logic/sample.h"
#include "editor_qt/logic/view_picture.h"
#include "mesh_makers.h"

#include <gtest/gtest.h>

namespace gmx::editor
{
	namespace
	{
		using Kind = OperationInput::Kind;
		using Button = OperationInput::Button;
		using math::Vector3d;

		/// A box in Edit Mode, seen from the front, a unit a pixel
		struct Bench
		{
			Editor editor;
			ViewState view;
			Id id;
			std::string popped;

			explicit Bench(const Placement& placement = {})
			{
				Object object;
				object.id = id = Id::New();
				object.placement = placement;
				object.shape = BoxMesh({-32, -32, -32}, {32, 32, 32}, {"dev/dev_measuregeneric01", "b"});
				editor.Map().Do("Add", [&](Document::Draft& draft) { draft.Put(object); });
				view.width = view.height = 1000;
				view.camera.LookFrom(Viewpoint::Front);
				view.camera.orthographic = true;
				view.camera.distance = view.camera.distance / view.camera.UnitsPerPixel(1000);
				editor.view = &view;
				editor.pointer = {&view, 0.0, 0.0};
				editor.window.popup = [this](const Menu& menu) {
					for (const auto& item : menu)
						popped += item.command + " ";
				};
				editor.Select(id, false);
				editor.SetMode(Mode::Edit);
			}

			void Pick(PartKind kind, std::initializer_list<std::uint32_t> which)
			{
				auto parts = MeshParts::Of(*editor.EditedMesh(), kind);
				for (const auto i : which)
					parts.Own()[i] = 1;
				parts.Follow(*editor.EditedMesh());
				editor.SetParts(parts);
			}
			void Mouse(Kind kind, double x, double y, Button button = Button::None, bool ctrl = false)
			{
				OperationInput input;
				input.kind = kind;
				input.at = {&view, x, y, ctrl};
				input.button = button;
				editor.Input(input);
				editor.UpdateStage();
			}
			void Wheel(double notches)
			{
				OperationInput input;
				input.kind = Kind::Wheel;
				input.at = editor.pointer;
				input.notches = notches;
				editor.Input(input);
				editor.UpdateStage();
			}
			void Press(std::initializer_list<const char*> keys)
			{
				for (const auto* key : keys)
				{
					OperationInput input;
					input.kind = Kind::Key;
					input.at = editor.pointer;
					input.key = *Key::Parse(key);
					editor.Input(input);
					editor.UpdateStage();
				}
			}
			void Set(const char* label, const Value& value)
			{
				ASSERT_TRUE(editor.Last());
				for (auto& row : editor.Last()->Settings(editor, [this](bool again) { editor.DoAgain(again); }))
				{
					if (row.label == label)
						return row.fields[0].set(value, false);
				}
				FAIL() << "no " << label;
			}
			std::string Undo() const { return editor.Map().NextUndo()->name; }
			MeshPtr Mesh() const { return std::get<MeshPtr>(editor.Map().Objects().Find(id)->shape); }
			Box Bounds() const { return OwnBoundsOf(*editor.Map().Objects().Find(id)); }
		};
	}

	TEST(EditorFaceOperation, ExtrudesAlongTheNormal)
	{
		Bench bench;
		bench.Pick(PartKind::Faces, {4});
		const auto state = bench.editor.Map().State();
		ASSERT_TRUE(bench.editor.commands.Run("mesh.extrude"));
		bench.Mouse(Kind::Move, 40, -23);
		// only up, onto the grid
		EXPECT_EQ(OwnBoundsOf(*bench.editor.Shown(bench.id)).high.z, 56.0);
		EXPECT_EQ(OwnBoundsOf(*bench.editor.Shown(bench.id)).high.x, 32.0);
		bench.Mouse(Kind::Press, 40, -23, Button::Right);
		EXPECT_EQ(bench.editor.Map().State(), state);
		EXPECT_EQ(bench.editor.EditedMesh()->FaceCount(), 6u);

		// nothing when it goes nowhere, but it can still be set
		bench.editor.commands.Run("mesh.extrude");
		bench.Press({"Enter"});
		EXPECT_EQ(bench.Mesh()->FaceCount(), 6u);
		bench.Set("Z", 16.0);
		EXPECT_EQ(bench.Mesh()->FaceCount(), 10u);
		EXPECT_EQ(bench.Bounds().high.z, 48.0);
		EXPECT_EQ(bench.Undo(), "Extrude Region and Move");
		EXPECT_EQ(bench.editor.Parts()->Faces().size(), 1u);
		bench.Set("Move X", 8.0);
		EXPECT_EQ(bench.Bounds().high.x, 40.0);
		const auto after = *bench.Mesh();
		bench.editor.commands.Run("edit.undo");
		EXPECT_EQ(bench.Mesh()->FaceCount(), 6u);
		EXPECT_EQ(bench.editor.Parts()->Faces().size(), 1u);
		bench.editor.commands.Run("edit.redo");
		EXPECT_EQ(bench.Mesh()->positions, after.positions);
		EXPECT_EQ(bench.Mesh()->cornerVerts, after.cornerVerts);
	}

	TEST(EditorFaceOperation, WorksInATurnedObject)
	{
		Bench bench({{1000000.0, 0.0, 64.0}, {0.0, 0.0, 90.0}, {2.0, 2.0, 2.0}});
		bench.Pick(PartKind::Faces, {4});
		const auto before = BoundsOf(*bench.editor.Map().Objects().Find(bench.id));
		bench.editor.commands.Run("mesh.extrude");
		bench.Press({"1", "6", "Enter"});
		const auto after = BoundsOf(*bench.editor.Map().Objects().Find(bench.id));
		// 16 in the world, wherever its front is
		EXPECT_NEAR(Length(after.high - after.low - (before.high - before.low)), 16.0, 1.0e-6);
		EXPECT_NEAR(bench.Bounds().high.z, 40.0, 1.0e-6);
	}

	TEST(EditorFaceOperation, InsetsWithDepth)
	{
		Bench bench;
		bench.Pick(PartKind::Faces, {4});
		bench.editor.pointer = {&bench.view, 100.0, -32.0};
		ASSERT_TRUE(bench.editor.commands.Run("mesh.inset"));
		bench.Mouse(Kind::Move, 91, -32);
		EXPECT_EQ(bench.editor.Running()->Status(bench.editor), "Thickness: 8   Depth: 0");
		bench.Mouse(Kind::Move, 91, -32, Button::None, true);
		bench.Mouse(Kind::Move, 107, -32, Button::None, true);
		EXPECT_EQ(bench.editor.Running()->Status(bench.editor), "Thickness: 8   Depth: -16");
		bench.Mouse(Kind::Press, 107, -32, Button::Left, true);
		EXPECT_FALSE(bench.editor.Running());
		EXPECT_EQ(bench.Mesh()->FaceCount(), 10u);
		const auto faces = bench.editor.Parts()->Faces();
		ASSERT_EQ(faces.size(), 1u);
		const auto mesh = EditMesh::From(*bench.Mesh());
		EXPECT_NEAR(mesh.FaceArea(faces[0]), 48.0 * 48.0, 1.0e-6);
		EXPECT_NEAR(mesh.FaceCentre(faces[0]).z, 16.0, 1.0e-6);
		bench.Set("Select Outer", true);
		EXPECT_EQ(bench.editor.Parts()->Faces().size(), 4u);
		bench.Set("Depth", 0.0);
		bench.Set("Thickness", 0.0);
		EXPECT_EQ(bench.Mesh()->FaceCount(), 6u);
		// the next one is like it
		bench.editor.commands.Run("edit.undo");
	}

	TEST(EditorFaceOperation, BevelsWithTheWheel)
	{
		Bench bench;
		bench.editor.commands.Run("mesh.select_all");
		bench.editor.pointer = {&bench.view, 100.0, 0.0};
		ASSERT_TRUE(bench.editor.commands.Run("mesh.bevel_edges"));
		bench.Mouse(Kind::Move, 109, 0);
		bench.Wheel(1.0);
		bench.Wheel(1.0);
		EXPECT_EQ(bench.editor.Running()->Status(bench.editor), "Offset: 8   Segments: 3   Profile: 0.5   Clamp");
		bench.Press({"Enter"});
		EXPECT_EQ(bench.Mesh()->FaceCount(), 6u + 12u * 3u + 8u * 7u);
		EXPECT_EQ(makers::Open(EditMesh::From(*bench.Mesh())), "");
		// past where the edges meet
		bench.Set("Segments", 1.0);
		bench.Set("Offset", 500.0);
		EXPECT_EQ(bench.Mesh()->VertexCount(), 6u);
		bench.Set("Offset", 4.0);
		EXPECT_EQ(bench.Mesh()->FaceCount(), 26u);
		bench.Set("Affect", std::string("vertices"));
		EXPECT_EQ(bench.Mesh()->FaceCount(), 14u);
		bench.editor.commands.Run("edit.undo");
		EXPECT_EQ(bench.Mesh()->FaceCount(), 6u);
		EXPECT_EQ(bench.Undo(), "Add");
	}

	TEST(EditorFaceOperation, ToolsRunWhenDragged)
	{
		Bench bench;
		bench.Pick(PartKind::Faces, {4});
		for (const auto* tool : {"tool.extrude", "tool.inset", "tool.bevel"})
		{
			ASSERT_TRUE(bench.editor.commands.Run(tool));
			const auto drag = bench.editor.toolDrags.find(bench.editor.tool);
			ASSERT_NE(drag, bench.editor.toolDrags.end());
			bench.editor.pointer = {&bench.view, 100.0, 0.0};
			const auto count = bench.Mesh()->FaceCount();
			bench.editor.Start(drag->second(bench.editor.pointer), true);
			bench.Mouse(Kind::Move, tool == std::string("tool.bevel") ? 120.0 : 80.0, -20);
			bench.Mouse(Kind::Release, tool == std::string("tool.bevel") ? 120.0 : 80.0, -20, Button::Left);
			EXPECT_FALSE(bench.editor.Running()) << tool;
			EXPECT_GT(bench.Mesh()->FaceCount(), count) << tool;
			bench.editor.commands.Run("edit.undo");
			EXPECT_EQ(bench.Mesh()->FaceCount(), count) << tool;
		}
		bench.editor.commands.Run("mesh.select_none");
		EXPECT_FALSE(bench.editor.toolDrags.at("tool.extrude")(bench.editor.pointer));
	}

	TEST(EditorFaceOperation, RightClickGoesOnToTheMouse)
	{
		Bench bench;
		auto click = [&](double x, double y, bool ctrl) {
			const Pointer at{&bench.view, x, y, ctrl};
			return std::ranges::any_of(bench.editor.rightClicks, [&](const auto& fn) { return fn(at); });
		};
		bench.Pick(PartKind::Faces, {4});
		EXPECT_FALSE(click(0, -100, false));
		EXPECT_TRUE(click(0, -100, true));
		EXPECT_EQ(bench.Mesh()->FaceCount(), 10u);
		EXPECT_NEAR(bench.Bounds().high.z, 100.0, 1.0e-3);
		// a vertex where there's nothing selected, then an edge to the next
		bench.editor.commands.Run("mesh.select_none");
		EXPECT_TRUE(click(200, -200, true));
		EXPECT_EQ(bench.Mesh()->VertexCount(), 13u);
		EXPECT_TRUE(click(240, -200, true));
		EXPECT_EQ(bench.Mesh()->VertexCount(), 14u);
		EXPECT_NEAR(bench.Bounds().high.x, 240.0, 1.0e-3);
	}

	TEST(EditorFaceOperation, EveryCommandRunsAndUndoes)
	{
		for (const auto* command : {"mesh.extrude_normals", "mesh.extrude_individual", "mesh.extrude_edges", "mesh.extrude_vertices", "mesh.poke", "mesh.solidify", "mesh.triangulate", "mesh.flip",
				 "mesh.recalculate", "mesh.recalculate_inside", "mesh.shade_smooth", "mesh.shade_flat", "mesh.shade_auto", "mesh.make_face", "mesh.fill", "mesh.grid_fill", "mesh.bridge", "mesh.to_quads",
				 "mesh.merge_distance", "mesh.dissolve_degenerate", "mesh.delete_loose"})
		{
			Bench bench;
			EXPECT_FALSE(bench.editor.commands.CanRun(command)) << command;
			bench.Pick(PartKind::Vertices, {0, 1, 2, 3, 4});
			const auto before = *bench.Mesh();
			const auto parts = *bench.editor.Parts();
			ASSERT_TRUE(bench.editor.commands.Run(command)) << command;
			if (bench.editor.Running())
				bench.Press({"8", "Enter"});
			ASSERT_FALSE(bench.editor.Running()) << command;
			ASSERT_TRUE(bench.editor.Last()) << command;
			EXPECT_EQ(EditMesh::From(*bench.Mesh()).Check(), "") << command;
			for (auto& row : bench.editor.Last()->Settings(bench.editor, [&](bool again) { bench.editor.DoAgain(again); }))
			{
				EXPECT_LE(row.label.size(), 14u) << row.label;
				EXPECT_TRUE(row.fields[0].set) << row.label;
			}
			if (bench.Undo() == "Add")
				continue;
			bench.editor.commands.Run("edit.undo");
			EXPECT_EQ(bench.Mesh()->cornerVerts, before.cornerVerts) << command;
			EXPECT_EQ(*bench.editor.Parts(), parts) << command;
		}
	}

	TEST(EditorFaceOperation, ExtrudeMenuFitsTheSelection)
	{
		Bench bench;
		bench.Pick(PartKind::Faces, {4});
		bench.editor.commands.Run("mesh.extrude_menu");
		EXPECT_EQ(bench.popped, "mesh.extrude mesh.extrude_normals mesh.extrude_individual ");
		bench.popped.clear();
		bench.Pick(PartKind::Vertices, {0});
		bench.editor.commands.Run("mesh.extrude_menu");
		EXPECT_EQ(bench.popped, "mesh.extrude_vertices ");
	}

	TEST(EditorFaceOperation, HiddenPartsStay)
	{
		Bench bench;
		auto mesh = std::make_shared<hammermesh::MeshData>(*bench.Mesh());
		mesh->SetVertexHidden(0, true);
		bench.editor.ChangeObject("Hide", false, bench.id, [&](Object& object) { object.shape = MeshPtr(mesh); });
		bench.editor.commands.Run("mesh.select_all");
		bench.editor.commands.Run("mesh.extrude");
		bench.Press({"8", "Enter"});
		EXPECT_EQ(EditMesh::From(*bench.Mesh()).Check(), "");
		EXPECT_EQ(bench.Mesh()->positions[0].x, -32.0);
	}
}
