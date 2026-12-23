#include "editor/edit_mesh.h"
#include "editor_qt/logic/editor.h"
#include "editor_qt/logic/mesh_tool.h"
#include "editor_qt/logic/pages.h"
#include "editor_qt/logic/sample.h"
#include "editor_qt/logic/select_operations.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <vector>

namespace gmx::editor
{
	namespace
	{
		using math::Vector3d;
		using Numbers = std::vector<std::uint32_t>;

		/// Quads in a square on the ground, 16 units each. Vertices and faces go along X first
		MeshPtr Grid(std::uint32_t across, std::uint32_t along)
		{
			auto mesh = std::make_shared<hammermesh::MeshData>();
			for (std::uint32_t y = 0; y <= along; ++y)
			{
				for (std::uint32_t x = 0; x <= across; ++x)
					mesh->positions.push_back({x * 16.0, y * 16.0, 0.0});
			}
			for (std::uint32_t y = 0; y < along; ++y)
			{
				for (std::uint32_t x = 0; x < across; ++x)
				{
					const auto v = y * (across + 1) + x;
					mesh->faceFirst.push_back(mesh->CornerCount());
					mesh->faceSize.push_back(4);
					for (const auto corner : {v, v + across + 1, v + across + 2, v + 1})
						mesh->cornerVerts.push_back(corner);
				}
			}
			mesh->materials = {"dev/dev_measuregeneric01"};
			hammermesh::RebuildEdges(*mesh);
			return mesh;
		}

		/// A mesh in Edit Mode, seen from above, a unit a pixel
		struct Desk
		{
			Editor editor;
			ViewState view;
			Id id;
			Vector3d at;

			explicit Desk(MeshPtr mesh, const Vector3d& place = {}) : at(place)
			{
				editor.pointer = {&view, 0.0, 0.0};
				id = Add(std::move(mesh), at);
				view.width = view.height = 1000;
				view.shading = Shading::Solid;
				view.camera.LookFrom(Viewpoint::Top);
				view.camera.orthographic = true;
				view.camera.target = at;
				view.camera.distance = view.camera.distance / view.camera.UnitsPerPixel(1000);
				editor.view = &view;
				editor.Select(id, false);
				editor.SetMode(Mode::Edit);
			}

			Id Add(MeshPtr mesh, const Vector3d& place)
			{
				Object object;
				object.id = Id::New();
				object.placement.origin = place;
				object.shape = std::move(mesh);
				editor.Map().Do("Add", [&](Document::Draft& draft) { draft.Put(object); });
				return object.id;
			}

			/// Pixels of a place on the ground
			void Click(double x, double y, bool shift = false, bool ctrl = false, bool alt = false, bool twice = false)
			{
				const auto seen = view.camera.See(at + Vector3d{x, y, 0.0}, view.height);
				editor.pointer = {.view = &view, .x = seen.x, .y = seen.y, .ctrl = ctrl, .shift = shift, .alt = alt, .twice = twice};
				editor.click(editor.pointer, view.camera);
			}
			void Give(OperationInput::Kind kind, double x, double y, OperationInput::Button button = OperationInput::Button::None, bool ctrl = false, bool shift = false)
			{
				OperationInput input;
				input.kind = kind;
				const auto seen = view.camera.See(at + Vector3d{x, y, 0.0}, view.height);
				input.at = {&view, seen.x, seen.y, ctrl, shift};
				input.button = button;
				editor.Input(input);
				editor.UpdateStage();
			}
			void Box(const Vector3d& a, const Vector3d& b, bool ctrl = false, bool shift = false)
			{
				const auto seen = view.camera.See(at + a, view.height);
				editor.pointer = {&view, seen.x, seen.y, ctrl, shift};
				editor.Start(editor.toolDrags.at("tool.select_box")(editor.pointer), true);
				Give(OperationInput::Kind::Move, b.x, b.y);
				Give(OperationInput::Kind::Release, b.x, b.y, OperationInput::Button::Left);
			}
			Numbers Picked(PartKind kind) const
			{
				const auto& parts = *editor.Parts();
				return kind == PartKind::Vertices ? parts.Vertices() : kind == PartKind::Edges ? parts.Edges() : parts.Faces();
			}
			std::uint32_t EdgeAt(std::uint32_t a, std::uint32_t b) const { return editor.EditMeshOf()->FindEdge(a, b); }

			void Pick(PartKind kind, const Numbers& which)
			{
				auto parts = MeshParts::Of(*editor.EditedMesh(), kind, editor.selectAlso);
				for (const auto i : which)
					parts.Own()[i] = 1;
				if (!which.empty())
					parts.active = which.back();
				parts.Follow(*editor.EditedMesh());
				editor.SetParts(std::move(parts));
			}
		};

		/// Puts the mesh back as it was, with other parts selected
		class Same : public Operation
		{
		public:
			explicit Same(PartKind kind) : kind_(kind) {}
			std::string Name() const override { return "Same"; }
			void Do(Stage& stage, bool) override
			{
				auto mesh = OpenMesh(*stage.Mesh(), *stage.partsBefore);
				PutMesh(stage, mesh, kind_);
			}

		private:
			PartKind kind_;
		};
	}

	TEST(EditorSelectKinds, SeveralAtOnce)
	{
		Desk desk(Grid(3, 3));
		auto& editor = desk.editor;
		editor.commands.Run("mesh.faces");
		desk.Pick(PartKind::Faces, {4});
		editor.commands.Run("mesh.vertices_extend");
		EXPECT_EQ(editor.Parts()->kind, PartKind::Vertices);
		EXPECT_TRUE(editor.Parts()->Picks(PartKind::Faces) && !editor.Parts()->Picks(PartKind::Edges));
		EXPECT_EQ(editor.Parts()->Faces(), (Numbers{4}));
		EXPECT_EQ(editor.Parts()->Active(PartKind::Faces), 4u);
		EXPECT_EQ(editor.Parts()->active, MeshParts::None);
		EXPECT_TRUE(editor.commands.IsOn("mesh.faces") && editor.commands.IsOn("mesh.vertices") && !editor.commands.IsOn("mesh.edges"));
		// the kinds stay on after a tool
		for (const auto kind : {PartKind::Vertices, PartKind::Faces})
		{
			editor.Start(std::make_unique<Same>(kind));
			EXPECT_EQ(editor.Parts()->Kinds(), 5);
			EXPECT_EQ(editor.Parts()->Faces(), (Numbers{4}));
		}
		editor.commands.Run("mesh.vertices_extend");
		EXPECT_EQ(editor.Parts()->Kinds(), 4);
		// never none
		editor.commands.Run("mesh.faces_extend");
		EXPECT_EQ(editor.Parts()->Kinds(), 4);
		EXPECT_EQ(editor.Parts()->Faces(), (Numbers{4}));
	}

	TEST(EditorSelectKinds, ExpandAndShrink)
	{
		Desk desk(Grid(3, 3));
		auto& editor = desk.editor;
		desk.Pick(PartKind::Vertices, {5});
		editor.commands.Run("mesh.faces_expand");
		EXPECT_EQ(editor.Parts()->Faces(), (Numbers{0, 1, 3, 4}));
		editor.commands.Run("mesh.vertices_expand");
		EXPECT_EQ(editor.Parts()->Vertices(), (Numbers{0, 1, 4, 5}));
		desk.Pick(PartKind::Faces, {});
		editor.commands.Run("mesh.select_all");
		editor.commands.Run("mesh.edges_expand");
		EXPECT_EQ(editor.Parts()->Edges().size(), 24u);
	}

	TEST(EditorSelectKinds, NothingOfWhatsHidden)
	{
		auto mesh = std::make_shared<hammermesh::MeshData>(*Grid(2, 1));
		mesh->SetFaceHidden(0, true);
		for (const auto kind : {PartKind::Vertices, PartKind::Edges, PartKind::Faces})
		{
			auto parts = MeshParts::Of(*mesh, kind);
			parts.SetAll(*mesh, true);
			EXPECT_EQ(parts.Faces(), (Numbers{1}));
			// the hidden face's own three
			EXPECT_EQ(parts.Edges().size(), 4u);
		}
	}

	TEST(EditorEditMeshOf, IsMadeOnce)
	{
		Desk desk(Grid(3, 3));
		auto& editor = desk.editor;
		const auto one = editor.EditMeshOf();
		ASSERT_TRUE(one);
		EXPECT_EQ(one->FaceCount(), 9u);
		desk.Pick(PartKind::Vertices, {1});
		EXPECT_EQ(editor.EditMeshOf(), one);
		editor.MoveSelected({0, 0, 8}, false);
		EXPECT_NE(editor.EditMeshOf(), one);
		EXPECT_EQ(editor.EditMeshOf()->Position(1).z, 8.0);
		editor.SetMode(Mode::Object);
		EXPECT_EQ(editor.EditMeshOf(), nullptr);
	}

	TEST(EditorSelectUndo, GoesBackThroughSelecting)
	{
		Desk desk(Grid(3, 3));
		auto& editor = desk.editor;
		auto& commands = editor.commands;
		const auto state = editor.Map().State();
		auto selected = [&] { return editor.Parts()->Vertices(); };
		desk.Pick(PartKind::Vertices, {1});
		desk.Pick(PartKind::Vertices, {2});
		desk.Pick(PartKind::Vertices, {2, 3});
		EXPECT_TRUE(commands.Run("edit.undo"));
		EXPECT_EQ(selected(), (Numbers{2}));
		EXPECT_EQ(editor.Parts()->active, 2u);
		commands.Run("edit.undo");
		EXPECT_EQ(selected(), (Numbers{1}));
		commands.Run("edit.redo");
		EXPECT_EQ(selected(), (Numbers{2}));
		EXPECT_EQ(editor.Map().State(), state);
		// an edit between, and more selecting after it
		editor.MoveSelected({0, 0, 8}, false);
		const auto moved = editor.Map().State();
		desk.Pick(PartKind::Vertices, {7});
		desk.Pick(PartKind::Vertices, {8});
		for (const auto& each : {Numbers{7}, Numbers{2}})
		{
			commands.Run("edit.undo");
			EXPECT_EQ(selected(), each);
			EXPECT_EQ(editor.Map().State(), moved);
		}
		commands.Run("edit.undo");
		EXPECT_EQ(editor.Map().State(), state);
		EXPECT_EQ(selected(), (Numbers{2}));
		commands.Run("edit.undo");
		commands.Run("edit.undo");
		EXPECT_TRUE(selected().empty());
		// and all the way forward
		for (const auto& each : {Numbers{1}, Numbers{2}, Numbers{2}, Numbers{7}, Numbers{8}})
		{
			EXPECT_TRUE(commands.Run("edit.redo"));
			EXPECT_EQ(selected(), each);
		}
		EXPECT_FALSE(commands.CanRun("edit.redo"));
		// the kind is a part of it
		commands.Run("mesh.faces");
		commands.Run("edit.undo");
		EXPECT_EQ(editor.selectMode, 0);
	}

	TEST(EditorSelectUndo, NothingToSave)
	{
		Editor editor;
		Object object;
		object.id = Id::New();
		object.shape = Grid(2, 2);
		editor.Map().Do("Add", [&](Document::Draft& draft) { draft.Put(object); });
		editor.commands.Run("edit.undo");
		ASSERT_FALSE(editor.Changed());
		editor.commands.Run("edit.redo");
		editor.Select(object.id, false);
		editor.SetMode(Mode::Edit);
		const auto state = editor.Map().State();
		editor.commands.Run("mesh.select_all");
		editor.commands.Run("edit.undo");
		EXPECT_TRUE(editor.Parts()->Empty());
		EXPECT_EQ(editor.Map().State(), state);
		// what's selected in one mesh isn't another's
		editor.SetMode(Mode::Object);
		editor.commands.Run("edit.undo");
		EXPECT_FALSE(editor.Changed());
	}

	// The grids' vertices are 16 apart, four pixels to a unit wouldn't change what's nearest

	TEST(EditorSelectClick, NearestPart)
	{
		for (const auto& at : {Vector3d{}, Vector3d{1000000.0, -1000000.0, 5000.0}})
		{
			Desk desk(Grid(8, 8), at);
			auto& commands = desk.editor.commands;
			desk.Click(17.0, 31.0);
			EXPECT_EQ(desk.Picked(PartKind::Vertices), (Numbers{19}));
			EXPECT_EQ(desk.editor.Parts()->active, 19u);
			desk.Click(33.0, 31.0, true);
			EXPECT_EQ(desk.Picked(PartKind::Vertices), (Numbers{19, 20}));
			desk.Click(17.0, 31.0, true);
			EXPECT_EQ(desk.Picked(PartKind::Vertices), (Numbers{20}));
			// within 75 pixels, across and down added up
			desk.Click(-30.0, -30.0);
			EXPECT_EQ(desk.Picked(PartKind::Vertices), (Numbers{0}));
			desk.Click(-40.0, -40.0, true);
			EXPECT_EQ(desk.Picked(PartKind::Vertices), (Numbers{0}));
			desk.Click(-40.0, -40.0);
			EXPECT_TRUE(desk.editor.Parts()->Empty());
			commands.Run("mesh.edges");
			desk.Click(8.0, 17.0);
			EXPECT_EQ(desk.Picked(PartKind::Edges), (Numbers{desk.EdgeAt(9, 10)}));
			commands.Run("mesh.faces");
			desk.Click(1.0, 1.0);
			EXPECT_EQ(desk.Picked(PartKind::Faces), (Numbers{0}));
			desk.Click(-1.0, -1.0);
			EXPECT_TRUE(desk.editor.Parts()->Empty());
			// all three at once: a dot, a line, then what's between
			commands.Run("mesh.vertices_extend");
			commands.Run("mesh.edges_extend");
			desk.Click(17.0, 17.0);
			EXPECT_EQ(desk.Picked(PartKind::Vertices), (Numbers{10}));
			desk.Click(24.0, 17.0);
			EXPECT_EQ(desk.Picked(PartKind::Edges), (Numbers{desk.EdgeAt(10, 11)}));
			EXPECT_EQ(desk.editor.Parts()->Active(PartKind::Edges), desk.EdgeAt(10, 11));
			desk.Click(24.0, 23.0);
			EXPECT_EQ(desk.Picked(PartKind::Faces), (Numbers{9}));
		}
	}

	TEST(EditorSelectClick, NotWhatsBehind)
	{
		// two sheets, one over the other
		auto mesh = std::make_shared<hammermesh::MeshData>(*Grid(2, 2));
		const auto top = *mesh;
		for (std::uint32_t v = 0; v < top.VertexCount(); ++v)
			mesh->positions.push_back({top.positions[v].x + 4.0, top.positions[v].y + 4.0, 64.0});
		for (std::uint32_t f = 0; f < top.FaceCount(); ++f)
		{
			mesh->faceFirst.push_back(mesh->CornerCount());
			mesh->faceSize.push_back(4);
			for (std::uint32_t c = 0; c < 4; ++c)
				mesh->cornerVerts.push_back(top.cornerVerts[top.FaceStart(f) + c] + top.VertexCount());
		}
		hammermesh::RebuildEdges(*mesh);
		Desk desk(mesh);
		auto& editor = desk.editor;
		desk.Click(15.0, 15.0);
		EXPECT_EQ(desk.Picked(PartKind::Vertices), (Numbers{13}));
		desk.Box({-8, -8, 0}, {64, 64, 0});
		EXPECT_EQ(desk.Picked(PartKind::Vertices), (Numbers{0, 1, 2, 3, 6, 9, 10, 11, 12, 13, 14, 15, 16, 17}));
		editor.commands.Run("mesh.xray");
		desk.Click(15.0, 15.0);
		EXPECT_EQ(desk.Picked(PartKind::Vertices), (Numbers{4}));
		desk.Box({-8, -8, 0}, {64, 64, 0});
		EXPECT_EQ(desk.Picked(PartKind::Vertices).size(), 18u);
		editor.commands.Run("mesh.xray");
		// another object over all of it
		desk.Add(BoxMesh({-64, -64, 100}, {64, 64, 110}, {"a"}), {});
		desk.Click(15.0, 15.0);
		EXPECT_TRUE(editor.Parts()->Empty());
		EXPECT_EQ(editor.mode, Mode::Edit);
		desk.Box({-8, -8, 0}, {64, 64, 0});
		EXPECT_TRUE(editor.Parts()->Empty());
		desk.view.shading = Shading::Wireframe;
		desk.Click(15.0, 15.0);
		EXPECT_EQ(desk.Picked(PartKind::Vertices), (Numbers{4}));
	}

	TEST(EditorSelectClick, NotUnderTheFloorItStandsOn)
	{
		Desk desk(BoxMesh({-32, -32, 0}, {32, 32, 64}, {"a"}));
		desk.Add(BoxMesh({-512, -512, -16}, {512, 512, 0}, {"a"}), {});
		desk.view.camera = Camera{{0, 0, 0}, 400.0, 20.0, 90.0, false, 50.0, {}};
		const auto seen = desk.view.camera.See({-32, -32, 0}, 1000);
		desk.editor.click({&desk.view, seen.x, seen.y}, desk.view.camera);
		EXPECT_EQ(desk.Picked(PartKind::Vertices), (Numbers{0}));
	}

	TEST(EditorSelectLoops, EdgesFacesAndRings)
	{
		Desk desk(Grid(4, 4));
		auto& editor = desk.editor;
		editor.commands.Run("mesh.edges");
		// along X through the middle
		desk.Click(24.0, 32.0, false, false, true);
		EXPECT_EQ(desk.Picked(PartKind::Edges).size(), 4u);
		EXPECT_EQ(desk.Picked(PartKind::Vertices), (Numbers{10, 11, 12, 13, 14}));
		desk.Click(32.0, 24.0, true, false, true);
		EXPECT_EQ(desk.Picked(PartKind::Edges).size(), 8u);
		desk.Click(32.0, 24.0, true, false, true);
		EXPECT_EQ(desk.Picked(PartKind::Vertices), (Numbers{10, 11, 12, 13, 14}));
		desk.Click(24.0, 32.0, false, true, true);
		EXPECT_EQ(desk.Picked(PartKind::Edges).size(), 5u);
		// a side, then all of the outline, then the side again
		for (const std::size_t count : {4u, 16u, 4u})
		{
			desk.Click(24.0, 0.0, false, false, true);
			EXPECT_EQ(desk.Picked(PartKind::Edges).size(), count);
		}
		editor.commands.Run("mesh.faces");
		desk.Click(24.0, 32.5, false, false, true);
		EXPECT_EQ(desk.Picked(PartKind::Faces), (Numbers{1, 5, 9, 13}));
		editor.commands.Run("mesh.vertices");
		desk.Click(24.0, 32.0, false, false, true);
		EXPECT_EQ(desk.Picked(PartKind::Vertices), (Numbers{10, 11, 12, 13, 14}));
		EXPECT_EQ(editor.Parts()->active, 11u);
	}

	TEST(EditorSelectLoops, ShortestPath)
	{
		Desk desk(Grid(6, 6));
		auto& editor = desk.editor;
		desk.Click(0.0, 0.0);
		desk.Click(48.0, 0.0, false, true);
		EXPECT_EQ(desk.Picked(PartKind::Vertices), (Numbers{0, 1, 2, 3}));
		EXPECT_EQ(editor.Parts()->active, 3u);
		// on from there
		desk.Click(48.0, 32.0, false, true);
		EXPECT_EQ(desk.Picked(PartKind::Vertices), (Numbers{0, 1, 2, 3, 10, 17}));
		// across the faces, by its settings
		desk.Click(0.0, 0.0);
		desk.Click(48.0, 48.0, false, true);
		EXPECT_EQ(desk.Picked(PartKind::Vertices).size(), 7u);
		ASSERT_TRUE(editor.Last());
		editor.Last()->Settings(editor, [&](bool again) { editor.DoAgain(again); })[0].fields[0].set(true, false);
		EXPECT_EQ(desk.Picked(PartKind::Vertices), (Numbers{0, 8, 16, 24}));
		// one step of undo however often it was changed
		editor.commands.Run("edit.undo");
		EXPECT_EQ(desk.Picked(PartKind::Vertices), (Numbers{0}));
		desk.Click(32.0, 16.0, true, true);
		EXPECT_EQ(desk.Picked(PartKind::Vertices), (Numbers{0, 1, 2, 7, 8, 9}));
		editor.commands.Run("mesh.faces");
		desk.Click(8.0, 8.0);
		desk.Click(40.0, 24.0, true, true);
		EXPECT_EQ(desk.Picked(PartKind::Faces), (Numbers{0, 1, 2, 6, 7, 8}));
		desk.Click(8.0, 8.0);
		desk.Click(72.0, 8.0, false, true);
		EXPECT_EQ(desk.Picked(PartKind::Faces), (Numbers{0, 1, 2, 3, 4}));
		editor.commands.Run("mesh.edges");
		desk.Click(8.0, 16.0);
		desk.Click(72.0, 16.0, false, true);
		EXPECT_EQ(desk.Picked(PartKind::Edges).size(), 5u);
	}

	TEST(EditorSelectParts, MoreLessAndLinked)
	{
		Desk desk(Grid(6, 6));
		auto& editor = desk.editor;
		desk.Pick(PartKind::Vertices, {24});
		editor.commands.Run("mesh.select_more");
		EXPECT_EQ(desk.Picked(PartKind::Faces).size(), 4u);
		editor.commands.Run("mesh.select_more");
		EXPECT_EQ(desk.Picked(PartKind::Faces).size(), 16u);
		editor.commands.Run("mesh.select_less");
		EXPECT_EQ(desk.Picked(PartKind::Faces).size(), 4u);
		editor.commands.Run("mesh.select_less");
		EXPECT_EQ(desk.Picked(PartKind::Vertices), (Numbers{24}));
		editor.Last()->Settings(editor, [&](bool again) { editor.DoAgain(again); })[0].fields[0].set(false, false);
		editor.commands.Run("mesh.select_linked");
		EXPECT_EQ(desk.Picked(PartKind::Vertices).size(), 49u);
		for (const char* kind : {"mesh.edges", "mesh.faces"})
		{
			editor.commands.Run(kind);
			desk.Click(8.0, 8.0);
			editor.commands.Run("mesh.select_more");
			editor.commands.Run("mesh.select_less");
			EXPECT_EQ(editor.Parts()->Count(), 1u) << kind;
			editor.commands.Run("mesh.select_linked");
			EXPECT_EQ(desk.Picked(PartKind::Faces).size(), 36u) << kind;
		}
	}

	TEST(EditorSelectParts, LinkedStopsAtMaterials)
	{
		auto mesh = std::make_shared<hammermesh::MeshData>(*Grid(4, 1));
		mesh->materials.push_back("other");
		mesh->SetMaterial(2, 1);
		mesh->SetMaterial(3, 1);
		Desk desk(mesh);
		auto& editor = desk.editor;
		editor.commands.Run("mesh.faces");
		desk.Click(8.0, 8.0);
		editor.commands.Run("mesh.select_linked_pick");
		EXPECT_EQ(desk.Picked(PartKind::Faces).size(), 4u);
		auto rows = editor.Last()->Settings(editor, [&](bool again) { editor.DoAgain(again); });
		rows[1].fields[0].set(true, false);
		EXPECT_EQ(desk.Picked(PartKind::Faces), (Numbers{0, 1}));
		desk.Click(56.0, 8.0);
		EXPECT_EQ(editor.materialSlot, 1);
		editor.commands.Run("mesh.similar_material");
		EXPECT_EQ(desk.Picked(PartKind::Faces), (Numbers{2, 3}));
	}

	TEST(EditorSelectParts, Similar)
	{
		Desk desk(BoxMesh({-32, -32, -8}, {32, 32, 8}, {"a"}));
		auto& editor = desk.editor;
		auto& commands = editor.commands;
		commands.Run("mesh.faces");
		const auto alike = [&](const Numbers& from, const char* by) {
			desk.Pick(editor.Parts()->kind, from);
			EXPECT_TRUE(commands.Run(std::string("mesh.similar_") + by)) << by;
			return editor.Parts()->Count();
		};
		EXPECT_EQ(alike({0}, "area"), 4u);
		EXPECT_EQ(alike({5}, "area"), 2u);
		EXPECT_EQ(alike({0}, "perimeter"), 4u);
		EXPECT_EQ(alike({0}, "normal"), 1u);
		EXPECT_EQ(alike({0}, "coplanar"), 1u);
		EXPECT_EQ(alike({0}, "sides"), 6u);
		commands.Run("mesh.edges");
		const auto low = desk.EdgeAt(0, 1), side = desk.EdgeAt(0, 4);
		EXPECT_EQ(alike({low}, "edge_length"), 8u);
		EXPECT_EQ(alike({side}, "edge_length"), 4u);
		EXPECT_EQ(alike({low}, "edge_direction"), 4u);
		EXPECT_EQ(alike({low}, "edge_angle"), 12u);
		EXPECT_EQ(alike({low}, "edge_faces"), 12u);
		commands.Run("mesh.vertices");
		EXPECT_EQ(alike({0}, "vertex_normal"), 1u);
		EXPECT_EQ(alike({0}, "vertex_faces"), 8u);
		EXPECT_EQ(alike({0}, "vertex_edges"), 8u);
		EXPECT_FALSE(commands.CanRun("mesh.similar_area"));
	}

	TEST(EditorSelectParts, ByTrait)
	{
		Desk desk(Grid(3, 3));
		auto& editor = desk.editor;
		auto& commands = editor.commands;
		commands.Run("mesh.edges");
		commands.Run("mesh.select_non_manifold");
		EXPECT_EQ(editor.Parts()->Count(), 12u);
		commands.Run("mesh.select_none");
		commands.Run("mesh.select_sharp");
		EXPECT_TRUE(editor.Parts()->Empty());
		commands.Run("mesh.select_by_sides");
		EXPECT_EQ(desk.Picked(PartKind::Faces).size(), 9u);
		commands.Run("mesh.faces");
		commands.Run("mesh.select_boundary");
		EXPECT_EQ(editor.selectMode, 1);
		EXPECT_EQ(editor.Parts()->Count(), 12u);
		commands.Run("mesh.vertices");
		commands.Run("mesh.select_none");
		commands.Run("mesh.select_random");
		EXPECT_EQ(editor.Parts()->Count(), 8u);
		Desk box(BoxMesh({-32, -32, -8}, {32, 32, 8}, {"a"}));
		box.editor.commands.Run("mesh.edges");
		box.editor.commands.Run("mesh.select_sharp");
		EXPECT_EQ(box.editor.Parts()->Count(), 12u);
		box.editor.commands.Run("mesh.faces");
		box.Pick(PartKind::Faces, {2});
		box.editor.commands.Run("mesh.select_mirror");
		EXPECT_EQ(box.Picked(PartKind::Faces), (Numbers{3}));
	}

	TEST(EditorSelectParts, HideAndReveal)
	{
		Desk desk(Grid(3, 3));
		auto& editor = desk.editor;
		auto& commands = editor.commands;
		commands.Run("mesh.faces");
		desk.Pick(PartKind::Faces, {0});
		const auto before = editor.EditedMesh();
		commands.Run("mesh.hide");
		EXPECT_TRUE(editor.EditedMesh()->FaceHidden(0));
		// the corner only that face has
		EXPECT_TRUE(editor.EditedMesh()->VertexHidden(0));
		EXPECT_FALSE(editor.EditedMesh()->VertexHidden(1));
		EXPECT_TRUE(editor.Parts()->Empty());
		commands.Run("mesh.select_all");
		EXPECT_EQ(editor.Parts()->Count(), 8u);
		commands.Run("edit.undo");
		commands.Run("edit.undo");
		EXPECT_FALSE(editor.EditedMesh()->FaceHidden(0));
		EXPECT_EQ(desk.Picked(PartKind::Faces), (Numbers{0}));
		commands.Run("edit.redo");
		EXPECT_TRUE(editor.EditedMesh()->FaceHidden(0));
		commands.Run("mesh.reveal");
		EXPECT_EQ(desk.Picked(PartKind::Faces), (Numbers{0}));
		EXPECT_FALSE(editor.EditedMesh()->VertexHidden(0));
		commands.Run("mesh.hide_unselected");
		commands.Run("mesh.select_none");
		commands.Run("mesh.select_all");
		EXPECT_EQ(desk.Picked(PartKind::Faces), (Numbers{0}));
		commands.Run("mesh.reveal");
		EXPECT_EQ(editor.Parts()->Count(), 9u);
		commands.Run("mesh.vertices");
		desk.Pick(PartKind::Vertices, {5});
		commands.Run("mesh.hide");
		commands.Run("mesh.select_all");
		EXPECT_EQ(editor.Parts()->Count(), 15u);
		EXPECT_EQ(desk.Picked(PartKind::Faces).size(), 5u);
		// a click goes through the hole
		desk.Click(16.0, 16.0);
		EXPECT_NE(desk.Picked(PartKind::Vertices), (Numbers{5}));
	}

	TEST(EditorSelectAreas, BoxLassoAndCircle)
	{
		Desk desk(Grid(4, 4));
		auto& editor = desk.editor;
		using Kind = OperationInput::Kind;
		using Button = OperationInput::Button;
		desk.Box({-4, -4, 0}, {20, 20, 0});
		EXPECT_EQ(desk.Picked(PartKind::Vertices), (Numbers{0, 1, 5, 6}));
		desk.Box({28, -4, 0}, {36, 4, 0}, false, true);
		EXPECT_EQ(desk.Picked(PartKind::Vertices), (Numbers{0, 1, 2, 5, 6}));
		desk.Box({-4, -4, 0}, {4, 4, 0}, true);
		EXPECT_EQ(desk.Picked(PartKind::Vertices), (Numbers{1, 2, 5, 6}));
		// Esc leaves it as it was
		editor.Start(std::make_unique<BoxSelectOperation>(true));
		desk.Give(Kind::Press, -4, -4, Button::Left);
		desk.Give(Kind::Move, 80, 80);
		desk.Give(Kind::Press, 80, 80, Button::Right);
		EXPECT_FALSE(editor.Running());
		EXPECT_EQ(desk.Picked(PartKind::Vertices), (Numbers{1, 2, 5, 6}));
		// edges all in it before ones that only touch it
		editor.commands.Run("mesh.edges");
		desk.Box({-4, -4, 0}, {20, 4, 0});
		EXPECT_EQ(desk.Picked(PartKind::Edges), (Numbers{desk.EdgeAt(0, 1)}));
		desk.Box({4, -4, 0}, {12, 4, 0});
		EXPECT_EQ(desk.Picked(PartKind::Edges), (Numbers{desk.EdgeAt(0, 1)}));
		editor.commands.Run("mesh.faces");
		desk.Box({4, 4, 0}, {20, 6, 0});
		EXPECT_EQ(desk.Picked(PartKind::Faces), (Numbers{0, 1}));
		editor.commands.Run("mesh.xray");
		desk.Box({4, 4, 0}, {20, 6, 0});
		EXPECT_TRUE(editor.Parts()->Empty());
		desk.Box({4, 4, 0}, {20, 10, 0});
		EXPECT_EQ(desk.Picked(PartKind::Faces), (Numbers{0}));
		editor.commands.Run("mesh.xray");
		editor.commands.Run("mesh.vertices");
		editor.commands.Run("mesh.select_none");

		// down one side and up the other, what's between them stays
		const auto corner = desk.view.camera.See({-4, -4, 0}, 1000);
		editor.pointer = {&desk.view, corner.x, corner.y, true};
		editor.Start(editor.rightDrag(editor.pointer), true);
		for (const auto& point : {Vector3d{68, -4, 0}, Vector3d{68, 68, 0}, Vector3d{60, 68, 0}, Vector3d{60, 8, 0}, Vector3d{4, 8, 0}, Vector3d{4, 68, 0}, Vector3d{-4, 68, 0}})
			desk.Give(Kind::Move, point.x, point.y);
		desk.Give(Kind::Release, -4, 68, Button::Right);
		EXPECT_EQ(desk.Picked(PartKind::Vertices), (Numbers{0, 1, 2, 3, 4, 5, 9, 10, 14, 15, 19, 20, 24}));

		editor.commands.Run("mesh.select_none");
		editor.commands.Run("select.circle");
		desk.Give(Kind::Move, 0, 32);
		desk.Give(Kind::Press, 0, 32, Button::Left);
		// 25 pixels
		EXPECT_EQ(desk.Picked(PartKind::Vertices), (Numbers{5, 6, 10, 11, 15, 16}));
		desk.Give(Kind::Move, 64, 32);
		EXPECT_EQ(desk.Picked(PartKind::Vertices).size(), 15u);
		desk.Give(Kind::Release, 64, 32, Button::Left);
		desk.Give(Kind::Press, 64, 32, Button::Middle);
		desk.Give(Kind::Release, 64, 32, Button::Middle);
		EXPECT_EQ(desk.Picked(PartKind::Vertices).size(), 9u);
		desk.Give(Kind::Press, 64, 32, Button::Right);
		EXPECT_FALSE(editor.Running());
		EXPECT_EQ(desk.Picked(PartKind::Vertices).size(), 9u);
		editor.commands.Run("edit.undo");
		EXPECT_TRUE(editor.Parts()->Empty());
	}

	TEST(EditorSelectAreas, LassosThatCrossThemselves)
	{
		// an eight
		const auto area = SelectArea::Lasso({{0, 0}, {100, 100}, {100, 0}, {0, 100}});
		EXPECT_TRUE(area.Has({10, 50}));
		EXPECT_TRUE(area.Has({90, 50}));
		EXPECT_FALSE(area.Has({50, 10}));
		EXPECT_FALSE(area.Has({50, 90}));
		EXPECT_TRUE(SelectArea::Lasso({}).Pieces().empty());
		EXPECT_TRUE(SelectArea::Lasso({{0, 0}, {5, 5}}).Pieces().empty());
		EXPECT_TRUE(SelectArea::Lasso({{0, 0}, {5, 0}, {10, 0}}).Pieces().empty());
	}

	TEST(EditorSelectObjects, AreasAndGroups)
	{
		Desk desk(BoxMesh({-16, -16, 0}, {16, 16, 32}, {"a"}));
		auto& editor = desk.editor;
		editor.SetMode(Mode::Object);
		const auto beside = desk.Add(BoxMesh({-16, -16, 0}, {16, 16, 32}, {"b"}), {64, 0, 0});
		const auto under = desk.Add(BoxMesh({-8, -8, -64}, {8, 8, -48}, {"b"}), {});
		const auto far = desk.Add(BoxMesh({-16, -16, 0}, {16, 16, 32}, {"a"}), {400, 0, 0});
		auto selected = [&] {
			std::vector<Id> ids(editor.selection.Ids().begin(), editor.selection.Ids().end());
			std::ranges::sort(ids);
			return ids;
		};
		auto these = [](std::vector<Id> ids) {
			std::ranges::sort(ids);
			return ids;
		};
		desk.Box({-20, -20, 0}, {80, 20, 0});
		EXPECT_EQ(selected(), these({desk.id, beside}));
		editor.commands.Run("mesh.xray");
		desk.Box({-20, -20, 0}, {80, 20, 0});
		EXPECT_EQ(selected(), these({desk.id, beside, under}));
		desk.Box({50, -20, 0}, {80, 20, 0}, true);
		EXPECT_EQ(selected(), these({desk.id, under}));
		editor.commands.Run("mesh.xray");

		editor.commands.Run("object.group");
		const auto group = editor.selection.Active();
		// taking one out of a group that's selected leaves the other
		desk.Box({-20, -20, 0}, {20, 20, 0}, true);
		EXPECT_EQ(selected(), these({under}));
		editor.commands.Run("edit.undo");
		editor.commands.Run("edit.redo");
		desk.Click(0.0, 0.0);
		EXPECT_EQ(selected(), these({desk.id}));
		desk.Click(0.0, 0.0, false, false, false, true);
		EXPECT_EQ(selected(), these({group}));
		desk.Click(400.0, 0.0);
		EXPECT_TRUE(editor.commands.Run("select.linked_data"));
		EXPECT_EQ(selected(), these({desk.id, far}));
		EXPECT_EQ(editor.selection.Active(), far);
		desk.Click(64.0, 0.0);
		editor.commands.Run("select.grouped_material");
		EXPECT_EQ(selected(), these({beside, under}));
		EXPECT_FALSE(editor.commands.CanRun("select.grouped_class"));

		// a circle shows it on the way, and Undo of something else puts nothing back wrong
		editor.commands.Run("select.none");
		editor.commands.Run("select.circle");
		desk.Give(OperationInput::Kind::Press, 400, 0, OperationInput::Button::Left);
		EXPECT_EQ(selected(), these({far}));
		editor.Cancel();
		EXPECT_TRUE(selected().empty());
	}

	TEST(EditorSelectObjects, TransferMode)
	{
		Desk desk(Grid(2, 2));
		auto& editor = desk.editor;
		const auto other = desk.Add(Grid(2, 2), {200, 0, 0});
		desk.Click(210.0, 8.0);
		EXPECT_EQ(editor.Editing(), desk.id);
		desk.Click(120.0, 120.0);
		editor.commands.Run("mesh.transfer_mode");
		EXPECT_EQ(editor.Editing(), desk.id);
		desk.Click(210.0, 8.0);
		editor.commands.Run("mesh.transfer_mode");
		EXPECT_EQ(editor.Editing(), other);
		EXPECT_EQ(editor.mode, Mode::Edit);
		EXPECT_EQ(editor.selection.Active(), other);
	}

	TEST(EditorSelectShown, MedianAndStatus)
	{
		Desk desk(Grid(2, 2), {100, 200, 300});
		auto& editor = desk.editor;
		EXPECT_TRUE(SidebarPanels(editor, desk.view, 0).empty());
		desk.Pick(PartKind::Vertices, {0, 1});
		auto panels = SidebarPanels(editor, desk.view, 0);
		ASSERT_EQ(panels.size(), 1u);
		auto& fields = panels[0].rows[0].fields;
		EXPECT_EQ(fields[0].Number(), 108.0);
		EXPECT_EQ(fields[2].Number(), 300.0);
		fields[2].set(310.0, false);
		fields[2].set(320.0, true);
		EXPECT_EQ(editor.EditedMesh()->positions[1].z, 20.0);
		EXPECT_EQ(editor.EditedMesh()->positions[4].z, 0.0);
		editor.commands.Run("edit.undo");
		EXPECT_EQ(editor.EditedMesh()->positions[1].z, 0.0);
		auto status = StatusOf(editor);
		EXPECT_NE(std::ranges::find(status, "Verts 2/9"), status.end());
		EXPECT_EQ(status.back(), "16 x 0 x 0");
		editor.commands.Run("mesh.edges_extend");
		status = StatusOf(editor);
		EXPECT_NE(std::ranges::find(status, "Edges 1/12"), status.end());
	}

	TEST(EditorSelectParts, FewFollowLikeAll)
	{
		auto mesh = std::make_shared<hammermesh::MeshData>(*Grid(40, 40));
		for (const auto face : {3u, 4u, 500u})
			mesh->SetFaceHidden(face, true);
		mesh->SetVertexHidden(200, true);
		const auto links = EditMesh::From(*mesh);
		std::uint32_t random = 1;
		for (const auto kinds : {1, 2, 4, 3, 5, 6, 7})
		{
			auto parts = MeshParts::Of(*mesh, PartKind::Vertices);
			parts.SetKinds(*mesh, static_cast<std::uint8_t>(kinds));
			for (int i = 0; i < 200; ++i)
			{
				PartsSelector selector(parts, *mesh, links);
				for (int k = 0; k < 4; ++k)
				{
					random = random * 1664525u + 1013904223u;
					const auto kind = static_cast<PartKind>((random >> 8) % 3);
					if (parts.Picks(kind))
						selector.Put(kind, (random >> 12) % static_cast<std::uint32_t>(parts.All(kind).size()), (random >> 5) % 3 != 0);
				}
				parts = selector.Finish();
				auto all = parts;
				all.Follow(*mesh);
				ASSERT_EQ(all, parts) << kinds << " " << i;
			}
			EXPECT_FALSE(parts.Empty());
		}
	}

	/// Three faces at an edge, a face turned round, loose edges and vertices, two that only touch at a vertex, one without
	/// an area and some hidden
	static MeshPtr Messy()
	{
		auto mesh = std::make_shared<hammermesh::MeshData>(*Grid(4, 4));
		const auto face = [&](std::initializer_list<std::uint32_t> vertices) {
			mesh->faceFirst.push_back(mesh->CornerCount());
			mesh->faceSize.push_back(static_cast<std::uint32_t>(vertices.size()));
			for (const auto vertex : vertices)
				mesh->cornerVerts.push_back(vertex);
		};
		for (const auto& at : {Vector3d{16, 16, 40}, Vector3d{32, 16, 40}, Vector3d{100, 0, 0}, Vector3d{120, 0, 0}, Vector3d{140, 9, 3}, Vector3d{-40, -40, 0}, Vector3d{200, 200, 200}, Vector3d{80, 80, 0}, Vector3d{80, 64, 0}})
			mesh->positions.push_back({at.x, at.y, at.z});
		face({6, 25, 26, 7});
		face({6, 7, 26, 25});
		face({24, 32, 33});
		face({0, 1, 2});
		hammermesh::RebuildEdges(*mesh);
		mesh->edges.push_back({27, 28});
		mesh->edges.push_back({28, 29});
		mesh->edges.push_back({4, 27});
		mesh->SetFaceHidden(10, true);
		mesh->SetVertexHidden(30, true);
		return mesh;
	}

	TEST(EditorSelectParts, AnythingOnAnyMesh)
	{
		auto two = std::make_shared<hammermesh::MeshData>();
		two->positions.push_back({0, 0, 0});
		for (const auto& mesh : {Messy(), MeshPtr(two), MeshPtr(std::make_shared<hammermesh::MeshData>()), BoxMesh({0, 0, 0}, {0, 0, 0}, {"a"}), BoxMesh({-1.0e-4, 0, 0}, {0, 1.0e6, 1}, {"a"})})
		{
			Desk desk(mesh);
			auto& editor = desk.editor;
			auto& commands = editor.commands;
			const auto state = editor.Map().State();
			std::vector<std::string> all;
			for (const auto& command : commands.All())
			{
				if (command.id.starts_with("mesh.sel") || command.id.starts_with("mesh.sim") || command.id.starts_with("mesh.hide") || command.id.starts_with("mesh.reveal") || command.id.starts_with("mesh.vert") ||
					command.id.starts_with("mesh.edge") || command.id.starts_with("mesh.face"))
					all.push_back(command.id);
			}
			std::uint32_t random = 7;
			const auto next = [&](std::uint32_t count) {
				random = random * 1664525u + 1013904223u;
				return (random >> 10) % count;
			};
			for (int i = 0; i < 600; ++i)
			{
				if (next(3) == 0)
					desk.Click(next(120) - 20.0, next(120) - 20.0, next(2) != 0, next(2) != 0, next(2) != 0);
				else if (next(8) == 0)
					desk.Box({next(100) - 20.0, next(100) - 20.0, 0}, {next(100) - 20.0, next(100) - 20.0, 0}, next(3) == 0, next(3) == 0);
				else if (next(12) == 0)
				{
					// not so far that the mesh is gone
					if (next(2))
						commands.Run("edit.redo");
					else if (editor.Map().State() != state)
						commands.Run("edit.undo");
				}
				else
				{
					const auto& id = all[next(static_cast<std::uint32_t>(all.size()))];
					commands.Run(id);
					// and the other way its checks can be
					if (auto* last = editor.Last())
					{
						auto rows = last->Settings(editor, [&](bool again) { editor.DoAgain(again); });
						for (auto& row : rows)
						{
							if (auto& field = row.fields[0]; field.kind == Property::Kind::Check && next(3) == 0)
								field.set(!std::get<bool>(field.value), false);
						}
					}
				}
				const auto parts = editor.Parts();
				ASSERT_TRUE(parts && parts->Fits(*editor.EditedMesh()));
				auto followed = *parts;
				followed.Follow(*editor.EditedMesh());
				ASSERT_EQ(followed, *parts) << i;
			}
			for (int i = 0; i < 2000 && editor.Map().State() != state; ++i)
				commands.Run("edit.undo");
			EXPECT_EQ(editor.Map().State(), state);
			EXPECT_EQ(editor.EditedMesh()->positions, mesh->positions);
			EXPECT_EQ(editor.EditedMesh()->hiddenFaces, mesh->hiddenFaces);
		}
	}

	// Run these with --gtest_also_run_disabled_tests
	namespace
	{
		template <class Fn>
		void Time(const char* what, Fn&& fn)
		{
			double least = 1.0e9, most = 0.0;
			for (int i = 0; i < 5; ++i)
			{
				const auto start = std::chrono::steady_clock::now();
				fn();
				const double took = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
				least = std::min(least, took);
				most = std::max(most, took);
			}
			std::printf("%-28s %8.2f to %8.2f ms\n", what, least, most);
		}
	}

	TEST(EditorSelectSpeed, DISABLED_HalfAMillionObjects)
	{
		Editor editor;
		editor.Open(LoadedMap::From(SampleMap(500000), "big"));
		ViewState view;
		view.width = 1244;
		view.height = 582;
		view.camera = {{0.0, 12000.0, 0.0}, 24000.0, 35.0, 80.0, false, 60.0, {}};
		const auto all = SelectArea::Box({-600, -280}, {600, 280}), circle = SelectArea::Circle({10, 10}, {30, 20}, 25.0);
		std::vector<SelectArea::Point> points;
		for (int i = 0; i < 200; ++i)
			points.push_back({std::cos(i * 0.0314) * (200 + i % 40), std::sin(i * 0.0314) * (200 + i % 30)});
		const auto lasso = SelectArea::Lasso(points);
		for (const bool through : {false, true})
		{
			editor.xray = through;
			std::vector<ObjectPtr> found;
			for (const auto& [name, area] : {std::pair{"big box", &all}, std::pair{"circle", &circle}, std::pair{"lasso", &lasso}})
			{
				Time(name, [&] { found = ObjectsIn(editor, view, view.camera, *area); });
				std::printf("%zu\n", found.size());
			}
			Time("selected", [&] { EXPECT_FALSE(SelectObjects(editor, editor.selection, found, SelectHow::Add).Empty()); });
		}
	}

	TEST(EditorSelectSpeed, DISABLED_MillionVertices)
	{
		Desk desk(Grid(1000, 1000));
		auto& editor = desk.editor;
		desk.view.camera.target = {8000.0, 8000.0, 0.0};
		desk.view.camera.orthographic = false;
		desk.view.camera.distance = 16000.0;
		Time("links", [&] { EXPECT_TRUE(std::make_shared<EditMesh>(EditMesh::From(*editor.EditedMesh()))); });
		editor.EditMeshOf();
		const auto all = SelectArea::Box({-500, -500}, {500, 500}), some = SelectArea::Circle({10, 10}, {30, 20}, 25.0);
		auto parts = *editor.Parts();
		Time("copy of the parts", [&] { auto copy = parts; EXPECT_TRUE(copy.Empty()); });
		Time("follow", [&] { parts.Follow(*editor.EditedMesh()); });
		for (const auto kind : {PartKind::Vertices, PartKind::Edges, PartKind::Faces})
		{
			parts.SetKind(*editor.EditedMesh(), kind);
			Time("in a big box", [&] { EXPECT_FALSE(PartsIn(editor, desk.view, desk.view.camera, all, kind).empty()); });
			Time("in a circle", [&] { EXPECT_FALSE(PartsIn(editor, desk.view, desk.view.camera, some, kind).empty()); });
			Time("circle selected", [&] { EXPECT_FALSE(SelectParts(editor, parts, desk.view, some, SelectHow::Add).Empty()); });
			Time("under the mouse", [&] { EXPECT_TRUE(PartUnder(editor, desk.view, desk.view.camera, 11.0, 17.0, MeshParts::Bit(kind))); });
			parts.SetAll(*editor.EditedMesh(), true);
			Time("less", [&] { PartsSelector selector(parts, *editor.EditedMesh(), *editor.EditMeshOf()); selector.Less(true); selector.Finish(); });
			Time("hidden", [&] { EXPECT_TRUE(HideParts(*editor.EditedMesh(), *editor.EditMeshOf(), parts, false)); });
			parts.SetAll(*editor.EditedMesh(), false);
			parts.Own()[5000] = 1;
			parts.Follow(*editor.EditedMesh());
			Time("linked", [&] { PartsSelector selector(parts, *editor.EditedMesh(), *editor.EditMeshOf()); selector.Linked({}); selector.Finish(); });
		}
	}
}
