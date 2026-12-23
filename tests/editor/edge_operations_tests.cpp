#include "editor_qt/logic/edge_operations.h"

#include "editor/bounds.h"
#include "editor/mapping.h"
#include "editor_qt/logic/mapping_page.h"
#include "editor_qt/logic/sample.h"
#include "editor_qt/logic/view_picture.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <random>

namespace gmx::editor
{
	namespace
	{
		using math::Vector3d;
		using hammermesh::MeshData;
		using Kind = OperationInput::Kind;
		using Button = OperationInput::Button;

		/// A box 64 across in Edit Mode, seen from the front with a unit a pixel
		struct Bench
		{
			Editor editor;
			ViewState view;
			Id id;
			Menu opened;

			explicit Bench(const Vector3d& at = {})
			{
				Object object;
				id = object.id = Id::New();
				object.placement.origin = at;
				object.shape = BoxMesh({-32, -32, -32}, {32, 32, 32}, {"a"});
				editor.Map().Do("Add", [&](Document::Draft& draft) { draft.Put(object); });
				view.width = view.height = 1000;
				view.camera.LookFrom(Viewpoint::Front);
				view.camera.target = at;
				view.camera.orthographic = true;
				view.camera.distance = view.camera.distance / view.camera.UnitsPerPixel(1000);
				editor.view = &view;
				editor.pointer = {&view, 0.0, 0.0};
				editor.window.popup = [this](const Menu& menu) { opened = menu; };
				editor.Select(id, false);
				editor.SetMode(Mode::Edit);
				editor.grid = 8.0;
			}

			const MeshData& Mesh() const { return *std::get<MeshPtr>(editor.Map().Objects().Find(id)->shape); }
			const MeshData& Shown() const { return *editor.EditedMesh(); }
			void Mouse(Kind kind, double x, double y, Button button = Button::None, double notches = 0.0, bool ctrl = false)
			{
				OperationInput input;
				input.kind = kind;
				input.at = {&view, x, y, ctrl};
				input.button = button;
				input.notches = notches;
				editor.Input(input);
				editor.UpdateStage();
			}
			void Press(const char* key)
			{
				OperationInput input;
				input.kind = Kind::Key;
				input.at = editor.pointer;
				input.key = *Key::Parse(key);
				editor.Input(input);
				editor.UpdateStage();
			}
			void At(double x, double y) { editor.pointer = {&view, x, y}; }
			void Pick(PartKind kind, const std::function<bool(std::uint32_t)>& which)
			{
				auto parts = MeshParts::Of(Mesh(), kind);
				for (std::uint32_t i = 0; i < parts.Own().size(); ++i)
					parts.Own()[i] = which(i);
				parts.Follow(Mesh());
				editor.SetParts(std::move(parts));
			}
			void All(PartKind kind)
			{
				Pick(kind, [](std::uint32_t) { return true; });
			}
			/// The heights vertices are at
			std::vector<double> Heights(const MeshData& mesh) const
			{
				std::vector<double> heights;
				for (std::uint32_t v = 0; v < mesh.VertexCount(); ++v)
					heights.push_back(mesh.positions[v].z);
				std::ranges::sort(heights);
				heights.erase(std::unique(heights.begin(), heights.end(), [](double a, double b) { return std::abs(a - b) < 1e-6; }), heights.end());
				return heights;
			}
		};

		void ExpectSame(const MeshData& a, const MeshData& b)
		{
			EXPECT_TRUE(a.positions == b.positions);
			EXPECT_TRUE(a.edges == b.edges);
			EXPECT_TRUE(a.cornerVerts == b.cornerVerts);
			EXPECT_TRUE(a.uvs == b.uvs);
			EXPECT_TRUE(a.faceMappings == b.faceMappings);
		}
	}

	TEST(EditorEdges, LoopCutByMouse)
	{
		for (const double far : {0.0, 1000000.0})
		{
			Bench bench({far, -far, 0});
			const auto before = bench.Mesh();
			ASSERT_TRUE(bench.editor.commands.Run("mesh.loop_cut"));
			// near the box's left side, an edge going up
			bench.Mouse(Kind::Move, -28, 3);
			EXPECT_NE(bench.editor.Running()->Status(bench.editor).find("Cuts: 1"), std::string::npos);
			ViewShapes shapes;
			bench.editor.Running()->Draw(bench.editor, bench.view, {}, shapes);
			ASSERT_EQ(shapes.over.size(), 4u);
			for (const auto& line : shapes.over)
				EXPECT_NEAR(line.from.z, 0.0, 1e-6);
			EXPECT_EQ(bench.Shown().FaceCount(), 6u);
			bench.Mouse(Kind::Press, -28, 3, Button::Left);
			ASSERT_TRUE(bench.editor.Running());
			EXPECT_EQ(bench.Shown().FaceCount(), 10u);
			bench.Mouse(Kind::Release, -28, 3, Button::Left);
			// up by 13 comes onto the grid at 16
			bench.Mouse(Kind::Move, -28, -10);
			EXPECT_EQ(bench.Heights(bench.Shown()), (std::vector<double>{-32, 16, 32}));
			bench.Mouse(Kind::Move, -28, 13, Button::None, 0.0, true);
			EXPECT_NEAR(bench.Heights(bench.Shown())[1], -10.0, 1e-6);
			EXPECT_EQ(bench.Mesh().FaceCount(), 6u);
			bench.Mouse(Kind::Press, -28, 13, Button::Left);
			EXPECT_FALSE(bench.editor.Running());
			EXPECT_EQ(bench.Mesh().FaceCount(), 10u);
			EXPECT_EQ(EditMesh::From(bench.Mesh()).Check(), "");
			const auto after = bench.Mesh();
			EXPECT_EQ(bench.editor.Parts()->Count(PartKind::Edges), 4u);
			bench.editor.commands.Run("edit.undo");
			ExpectSame(bench.Mesh(), before);
			bench.editor.commands.Run("edit.redo");
			ExpectSame(bench.Mesh(), after);
		}
	}

	TEST(EditorEdges, LoopCutKeysAndSettings)
	{
		Bench bench;
		auto& editor = bench.editor;
		const auto state = editor.Map().State();
		editor.commands.Run("mesh.loop_cut");
		bench.Mouse(Kind::Move, -28, 0);
		bench.Mouse(Kind::Wheel, -28, 0, Button::None, 1.0);
		bench.Mouse(Kind::Wheel, -28, 0, Button::None, 1.0);
		bench.Mouse(Kind::Press, -28, 0, Button::Left);
		bench.Press("Esc");
		EXPECT_EQ(editor.Map().State(), state);
		EXPECT_FALSE(editor.Running());

		// typed, and the right button for the middle
		editor.commands.Run("mesh.loop_cut");
		bench.Mouse(Kind::Move, -28, 0);
		bench.Press("3");
		bench.Press("Enter");
		bench.Mouse(Kind::Move, -28, -20);
		bench.Mouse(Kind::Press, -28, -20, Button::Right);
		EXPECT_EQ(bench.Heights(bench.Mesh()), (std::vector<double>{-32, -16, 0, 16, 32}));
		EXPECT_EQ(static_cast<PartKind>(editor.selectMode), PartKind::Edges);
		auto changed = [&](bool again) { editor.DoAgain(again); };
		editor.Last()->Settings(editor, changed)[0].fields[0].set(1.0, false);
		EXPECT_EQ(bench.Heights(bench.Mesh()), (std::vector<double>{-32, 0, 32}));
		editor.Last()->Settings(editor, changed)[2].fields[0].set(0.5, false);
		const auto up = bench.Heights(bench.Mesh())[1];
		EXPECT_NEAR(std::abs(up), 16.0, 1e-6);
		// all of them the same way
		editor.Last()->Settings(editor, changed)[0].fields[0].set(3.0, false);
		const auto heights = bench.Heights(bench.Mesh());
		ASSERT_EQ(heights.size(), 5u);
		EXPECT_NEAR(heights[1], -16 + std::copysign(8.0, up), 1e-6);
		EXPECT_NEAR(heights[3], 16 + std::copysign(8.0, up), 1e-6);
		editor.commands.Run("edit.undo");
		EXPECT_EQ(bench.Mesh().FaceCount(), 6u);
		EXPECT_EQ(editor.Map().State(), state);
	}

	TEST(EditorEdges, LoopCutTool)
	{
		Bench bench;
		auto& editor = bench.editor;
		ASSERT_TRUE(editor.commands.Run("tool.loop_cut"));
		bench.At(-28, 4);
		EXPECT_TRUE(std::ranges::any_of(editor.handles, [&](const auto& handles) { return handles->Hover(editor, editor.pointer); }));
		EXPECT_TRUE(editor.toolClicks["tool.loop_cut"](editor.pointer));
		EXPECT_EQ(bench.Heights(bench.Mesh()), (std::vector<double>{-32, 0, 32}));
		editor.Start(editor.toolDrags["tool.loop_cut"](editor.pointer), true);
		bench.Mouse(Kind::Move, -28, 28);
		bench.Mouse(Kind::Release, -28, 28, Button::Left);
		EXPECT_FALSE(editor.Running());
		EXPECT_EQ(bench.Mesh().FaceCount(), 14u);
	}

	TEST(EditorEdges, GAgainSlides)
	{
		Bench bench;
		auto& editor = bench.editor;
		bench.At(-28, 4);
		editor.toolClicks["tool.loop_cut"](editor.pointer);
		editor.commands.Run("object.move");
		ASSERT_EQ(editor.Running()->Name(), "Move");
		bench.Press("G");
		ASSERT_EQ(editor.Running()->Name(), "Edge Slide");
		bench.Mouse(Kind::Move, -28, -12);
		EXPECT_EQ(bench.Heights(bench.Shown()), (std::vector<double>{-32, 16, 32}));
		bench.Press("G");
		EXPECT_EQ(editor.Running()->Name(), "Move");
		bench.Press("Esc");
		EXPECT_EQ(bench.Heights(bench.Shown()), (std::vector<double>{-32, 0, 32}));
		// one vertex goes along an edge
		bench.Pick(PartKind::Vertices, [](std::uint32_t v) { return v == 0; });
		bench.At(-32, 32);
		editor.commands.Run("object.move");
		bench.Press("G");
		ASSERT_EQ(editor.Running()->Name(), "Vertex Slide");
		bench.Mouse(Kind::Move, -32, 23);
		EXPECT_NEAR(bench.Shown().positions[0].z, -24.0, 1e-6);
		bench.Mouse(Kind::Move, -20, 33);
		EXPECT_NEAR(bench.Shown().positions[0].z, -32.0, 1e-6);
		EXPECT_NEAR(bench.Shown().positions[0].x, -24.0, 1e-6);
		bench.Press("Enter");
		EXPECT_EQ(EditMesh::From(bench.Mesh()).Check(), "");
		editor.commands.Run("edit.undo");
		EXPECT_NEAR(bench.Mesh().positions[0].x, -32.0, 1e-9);
	}

	TEST(EditorEdges, UvsStayUnderAHandsSlide)
	{
		Bench bench;
		auto& editor = bench.editor;
		bench.All(PartKind::Faces);
		ASSERT_TRUE(editor.commands.Run("uv.cube"));
		// from where a corner is, for each face
		auto check = [&](const MeshData& mesh) {
			for (std::uint32_t f = 0; f < mesh.FaceCount(); ++f)
			{
				ASSERT_EQ(mesh.Mapping(f).mapping, hammermesh::UvMapping);
				for (auto c = mesh.FaceStart(f), end = c + mesh.FaceSize(f); c < end; ++c)
				{
					const auto& p = mesh.positions[mesh.cornerVerts[c]];
					double low = 1e9;
					for (const double at : {p.x * 4.0, p.y * 4.0})
						low = std::min(low, std::abs(mesh.Uv(c).u - at));
					EXPECT_LT(low, 0.01);
					low = 1e9;
					for (const double at : {-p.z * 4.0, -p.y * 4.0})
						low = std::min(low, std::abs(mesh.Uv(c).v - at));
					EXPECT_LT(low, 0.01);
				}
			}
		};
		check(bench.Mesh());
		editor.commands.Run("mesh.loop_cut");
		bench.Mouse(Kind::Move, -28, 3);
		bench.Press("2");
		bench.Press("Enter");
		bench.Mouse(Kind::Move, -28, -2, Button::None, 0.0, true);
		check(bench.Shown());
		bench.Mouse(Kind::Press, -28, -2, Button::Left);
		check(bench.Mesh());
	}

	TEST(EditorEdges, RipMovesWhatItOpened)
	{
		Bench bench;
		auto& editor = bench.editor;
		bench.At(-28, 4);
		editor.toolClicks["tool.loop_cut"](editor.pointer);
		const auto before = bench.Mesh();
		bench.At(0, -10);
		ASSERT_TRUE(editor.commands.Run("mesh.rip"));
		bench.Mouse(Kind::Move, 0, -18);
		EXPECT_EQ(bench.Shown().VertexCount(), 16u);
		EXPECT_EQ(bench.Heights(bench.Shown()), (std::vector<double>{-32, 0, 8, 32}));
		bench.Mouse(Kind::Press, 0, -18, Button::Left);
		EXPECT_EQ(bench.Mesh().VertexCount(), 16u);
		EXPECT_EQ(EditMesh::From(bench.Mesh()).Check(), "");
		editor.commands.Run("edit.undo");
		ExpectSame(bench.Mesh(), before);
	}

	TEST(EditorEdges, KnifeCutsWhatsDrawn)
	{
		for (const double far : {0.0, 1000000.0})
		{
			Bench bench({far, 0, -far});
			auto& editor = bench.editor;
			const auto before = bench.Mesh();
			auto click = [&](double x, double y) {
				bench.Mouse(Kind::Move, x, y);
				bench.Mouse(Kind::Press, x, y, Button::Left);
				bench.Mouse(Kind::Release, x, y, Button::Left);
			};
			ASSERT_TRUE(editor.commands.Run("mesh.knife"));
			// past the box on both sides, only the front
			click(-50, 5);
			click(50, 5);
			EXPECT_EQ(bench.Shown().FaceCount(), 6u);
			bench.Press("Enter");
			EXPECT_EQ(bench.Mesh().FaceCount(), 7u);
			EXPECT_EQ(EditMesh::From(bench.Mesh()).Check(), "");
			EXPECT_NEAR(bench.Heights(bench.Mesh())[1], -5.0, 1e-6);
			editor.commands.Run("edit.undo");
			ExpectSame(bench.Mesh(), before);

			// all the way through
			editor.commands.Run("mesh.knife");
			bench.Press("C");
			click(-50, 5);
			click(50, 5);
			bench.Press("Enter");
			EXPECT_EQ(bench.Mesh().FaceCount(), 10u);
			EXPECT_EQ(bench.Mesh().VertexCount(), 12u);
			editor.commands.Run("edit.undo");

			// a triangle inside, closed by a second click, and one that's taken back
			editor.commands.Run("mesh.knife");
			click(-15, 12);
			click(15, 12);
			click(0, -15);
			OperationInput again;
			again.kind = Kind::Press;
			again.button = Button::Left;
			again.at = {&bench.view, 0, -15};
			again.at.twice = true;
			editor.Input(again);
			click(-28, 25);
			click(20, 25);
			bench.Press("Ctrl Z");
			bench.Press("Ctrl Z");
			bench.Press("Enter");
			EXPECT_EQ(bench.Mesh().VertexCount(), 11u);
			EXPECT_EQ(EditMesh::From(bench.Mesh()).Check(), "");
			editor.commands.Run("edit.undo");

			// corners and middles take it
			editor.commands.Run("mesh.knife");
			click(-29, -30);
			OperationInput input;
			input.at = {&bench.view, 20, 27, false, true};
			editor.Input(input);
			input.kind = Kind::Press;
			input.button = Button::Left;
			editor.Input(input);
			bench.Press("Enter");
			ASSERT_EQ(bench.Mesh().FaceCount(), 7u);
			ASSERT_EQ(bench.Mesh().VertexCount(), 9u);
			EXPECT_NEAR(bench.Mesh().positions[8].x, 0.0, 1e-9);
			EXPECT_NEAR(bench.Mesh().positions[8].z, -32.0, 1e-9);
			editor.commands.Run("edit.undo");

			// level with A
			editor.commands.Run("mesh.knife");
			click(-50, 5);
			bench.Press("A");
			click(50, 14);
			bench.Press("Enter");
			EXPECT_EQ(bench.Heights(bench.Mesh()).size(), 3u);
			editor.commands.Run("edit.undo");
			const auto state = editor.Map().State();
			editor.commands.Run("mesh.knife");
			click(-50, 5);
			click(50, 14);
			bench.Press("Esc");
			EXPECT_EQ(editor.Map().State(), state);
		}
	}

	TEST(EditorEdges, PolyBuild)
	{
		Bench bench;
		auto& editor = bench.editor;
		// the front alone
		bench.Pick(PartKind::Faces, [&](std::uint32_t f) {
			const auto& mesh = bench.Mesh();
			for (auto c = mesh.FaceStart(f), end = c + mesh.FaceSize(f); c < end; ++c)
			{
				if (mesh.positions[mesh.cornerVerts[c]].y > 0.0)
					return true;
			}
			return false;
		});
		editor.commands.Run("mesh.delete_faces");
		ASSERT_EQ(bench.Mesh().FaceCount(), 1u);
		ASSERT_TRUE(editor.commands.Run("tool.poly_build"));
		auto check = [&](std::uint32_t faces, double area) {
			ASSERT_EQ(bench.Mesh().FaceCount(), faces);
			const auto mesh = EditMesh::From(bench.Mesh());
			EXPECT_EQ(mesh.Check(), "");
			double all = 0.0;
			for (const auto f : mesh.Faces())
			{
				// all of them to the front
				EXPECT_LT(mesh.FaceNormal(f).y, -0.99);
				all += mesh.FaceArea(f);
			}
			EXPECT_NEAR(all, area, 1e-6);
		};
		// its right edge out by 32
		bench.At(33, 0);
		editor.Start(editor.toolDrags["tool.poly_build"](editor.pointer), true);
		bench.Mouse(Kind::Move, 33, 0);
		bench.Mouse(Kind::Move, 65, 0);
		bench.Mouse(Kind::Release, 65, 0, Button::Left);
		check(2, 4096 + 2048);
		// a triangle on top
		EXPECT_TRUE(editor.toolClicks["tool.poly_build"]({&bench.view, 0, -50, true}));
		check(3, 4096 + 2048 + 512);
		// a quad between the triangle and the edge beside it
		EXPECT_TRUE(editor.toolClicks["tool.poly_build"]({&bench.view, 30, -34, true}));
		ASSERT_EQ(bench.Mesh().FaceCount(), 4u);
		EXPECT_EQ(EditMesh::From(bench.Mesh()).Check(), "");
		editor.commands.Run("edit.undo");
		// and a face away
		EXPECT_TRUE(editor.toolClicks["tool.poly_build"]({&bench.view, -10, 20, false, true}));
		EXPECT_EQ(bench.Mesh().FaceCount(), 2u);
	}

	TEST(EditorEdges, KnifeTool)
	{
		Bench bench;
		auto& editor = bench.editor;
		ASSERT_TRUE(editor.commands.Run("tool.knife"));
		bench.At(-50, 0);
		editor.Start(editor.toolDrags["tool.knife"](editor.pointer), true);
		bench.Mouse(Kind::Move, 50, 0);
		bench.Mouse(Kind::Release, 50, 0, Button::Left);
		ASSERT_TRUE(editor.Running());
		bench.Press("Enter");
		EXPECT_EQ(bench.Mesh().FaceCount(), 7u);
	}

	TEST(EditorEdges, SeparateMakesObjects)
	{
		Bench bench;
		auto& editor = bench.editor;
		bench.Pick(PartKind::Faces, [](std::uint32_t f) { return f < 2; });
		const auto count = editor.ObjectCount();
		ASSERT_TRUE(editor.commands.Run("mesh.separate_selection"));
		EXPECT_EQ(editor.ObjectCount(), count + 1);
		EXPECT_EQ(bench.Mesh().FaceCount(), 4u);
		EXPECT_TRUE(editor.Parts()->Empty());
		EXPECT_EQ(editor.mode, Mode::Edit);
		editor.commands.Run("edit.undo");
		EXPECT_EQ(editor.ObjectCount(), count);
		EXPECT_EQ(bench.Mesh().FaceCount(), 6u);
		EXPECT_EQ(editor.Parts()->Count(), 2u);
		editor.commands.Run("edit.redo");
		EXPECT_EQ(editor.ObjectCount(), count + 1);
		// the two are apart in the piece that was taken off
		EXPECT_FALSE(editor.commands.Run("mesh.separate_selection"));
		editor.commands.Run("edit.undo");
		editor.commands.Run("mesh.split");
		editor.commands.Run("mesh.separate_loose");
		EXPECT_EQ(editor.ObjectCount(), count + 2);
	}

	TEST(EditorEdges, MergeGoesByWhatWasPicked)
	{
		Bench bench;
		auto& editor = bench.editor;
		bench.Pick(PartKind::Vertices, [](std::uint32_t) { return false; });
		EXPECT_FALSE(editor.commands.CanRun("mesh.merge"));
		for (const std::uint32_t v : {5u, 1u, 4u})
		{
			auto parts = *editor.Parts();
			parts.vertices[v] = 1;
			parts.active = v;
			parts.Follow(bench.Mesh());
			editor.SetParts(std::move(parts));
		}
		EXPECT_EQ(editor.Parts()->order, (std::vector<std::uint32_t>{5, 1, 4}));
		const auto first = bench.Mesh().positions[5], last = bench.Mesh().positions[4];
		editor.commands.Run("mesh.merge");
		EXPECT_FALSE(bench.opened.empty());
		ASSERT_TRUE(editor.commands.Run("mesh.merge_first"));
		EXPECT_EQ(bench.Mesh().VertexCount(), 6u);
		ASSERT_EQ(editor.Parts()->Count(), 1u);
		EXPECT_EQ(bench.Mesh().positions[editor.Parts()->Vertices()[0]].x, first.x);
		editor.commands.Run("edit.undo");
		ASSERT_TRUE(editor.commands.Run("mesh.merge_last"));
		EXPECT_EQ(bench.Mesh().positions[editor.Parts()->Vertices()[0]].x, last.x);
	}

	TEST(EditorMapping, PanelWorksOnPickedFacesAndWholeMeshes)
	{
		Bench bench({128, 0, 0});
		auto& editor = bench.editor;
		editor.window.textureSize = [](const std::string&) { return std::pair(256, 128); };
		bench.Pick(PartKind::Faces, [](std::uint32_t) { return false; });
		EXPECT_FALSE(MappingPanel(editor).rows[0].fields[0].set);
		bench.Pick(PartKind::Faces, [](std::uint32_t f) { return f == 0; });
		const auto before = bench.Mesh();
		auto row = [&](std::size_t i) { return MappingPanel(editor).rows[i]; };
		EXPECT_EQ(std::get<std::string>(row(0).fields[0].value), "world");
		row(1).fields[0].set(0.5, false);
		row(2).fields[1].set(12.0, false);
		row(3).fields[0].set(90.0, false);
		EXPECT_NEAR(row(1).fields[0].Number(), 0.5, 1e-6);
		EXPECT_NEAR(row(2).fields[1].Number(), 12.0, 1e-3);
		EXPECT_NEAR(row(3).fields[0].Number(), 90.0, 1e-6);
		EXPECT_FALSE(bench.Mesh().Mapping(0) == before.Mapping(0));
		for (std::uint32_t f = 1; f < 6; ++f)
			EXPECT_TRUE(bench.Mesh().Mapping(f) == before.Mapping(f));
		row(5).fields[0].set({}, false);
		const auto fitted = TextureOf(bench.Mesh().Mapping(0), MatrixOf({{128, 0, 0}, {}, {1, 1, 1}}), {256, 128});
		// turned by 90 degrees, so its width goes up the wall
		EXPECT_NEAR(std::abs(fitted.scale[0]), 0.25, 1e-6);
		EXPECT_NEAR(std::abs(fitted.scale[1]), 0.5, 1e-6);
		for (int i = 0; i < 4; ++i)
			editor.commands.Run("edit.undo");
		EXPECT_TRUE(bench.Mesh().faceMappings == before.faceMappings);

		// to uvs and back looks the same
		row(0).fields[0].set(std::string("uv"), false);
		EXPECT_EQ(bench.Mesh().Mapping(0).mapping, hammermesh::UvMapping);
		EXPECT_FALSE(row(1).fields[0].set);
		row(0).fields[0].set(std::string("face"), false);
		EXPECT_NEAR(row(1).fields[0].Number(), 0.25, 1e-6);
		EXPECT_NEAR(row(3).fields[0].Number(), 0.0, 1e-4);

		editor.SetMode(Mode::Object);
		row(1).fields[1].set(0.125, false);
		for (std::uint32_t f = 0; f < 6; ++f)
			EXPECT_NEAR(bench.Mesh().Mapping(f).scale[1], 0.125, 1e-6);
	}

	TEST(EditorEdges, NothingOnRandomSelectionsBreaks)
	{
		std::mt19937 engine(21);
		const char* commands[] = {"mesh.connect", "mesh.subdivide", "mesh.rotate_edge", "mesh.rotate_edge_back", "mesh.split", "mesh.delete_vertices", "mesh.delete_edges", "mesh.delete_faces",
			"mesh.delete_edges_faces", "mesh.delete_only_faces", "mesh.dissolve_vertices", "mesh.dissolve_edges", "mesh.dissolve_faces", "mesh.dissolve_limited", "mesh.dissolve", "mesh.collapse",
			"mesh.delete_loops", "mesh.merge_center", "mesh.merge_cursor", "mesh.merge_first", "mesh.separate_selection", "mesh.separate_material", "mesh.separate_loose", "uv.unwrap", "uv.cube",
			"uv.from_view", "uv.reset", "mesh.loop_cut", "mesh.edge_slide", "mesh.vertex_slide", "mesh.rip", "mesh.knife", "mesh.knife"};
		for (int round = 0; round < 60; ++round)
		{
			Bench bench(round % 3 ? Vector3d() : Vector3d(500000, 0, -40000));
			auto& editor = bench.editor;
			for (int i = 0; i < 12 && bench.Mesh().VertexCount() && bench.Mesh().VertexCount() < 3000; ++i)
			{
				const auto kind = static_cast<PartKind>(engine() % 3);
				const auto of = 1 + engine() % 5;
				bench.Pick(kind, [&](std::uint32_t) { return engine() % of == 0; });
				bench.At(double(engine() % 80) - 40.0, double(engine() % 80) - 40.0);
				const auto* name = commands[engine() % std::size(commands)];
				const auto was = bench.Mesh();
				const auto parts = *editor.Parts();
				const auto count = editor.ObjectCount();
				const auto state = editor.Map().State();
				if (!editor.commands.Run(name))
					continue;
				if (editor.Running())
				{
					bench.Mouse(Kind::Move, double(engine() % 80) - 40.0, double(engine() % 80) - 40.0);
					bench.Mouse(Kind::Wheel, editor.pointer.x, editor.pointer.y, Button::None, 1.0);
					for (int k = 0; k < 4 && editor.Running(); ++k)
					{
						const char* keys[] = {"E", "F", "C", "2", "A", "Enter"};
						bench.Press(keys[engine() % 6]);
						if (editor.Running() && engine() % 2)
							bench.Mouse(Kind::Press, editor.pointer.x, editor.pointer.y, Button::Left);
						if (editor.Running() && engine() % 2)
							bench.Mouse(Kind::Release, editor.pointer.x, editor.pointer.y, Button::Left);
						if (editor.Running())
							bench.Mouse(Kind::Move, double(engine() % 200) - 100.0, double(engine() % 200) - 100.0);
						ASSERT_TRUE(!editor.Running() || editor.Parts()->Fits(bench.Shown())) << name;
					}
					if (editor.Running() && engine() % 4 == 0)
					{
						bench.Press("Esc");
						ASSERT_EQ(editor.Map().State(), state) << name;
						continue;
					}
					if (editor.Running())
						bench.Press("Enter");
					if (editor.Running())
						bench.Press("Esc");
				}
				ASSERT_EQ(EditMesh::From(bench.Mesh()).Check(), "") << name;
				ASSERT_TRUE(editor.Parts()->Fits(bench.Mesh())) << name;
				if (editor.Last() && engine() % 2)
				{
					auto rows = editor.Last()->Settings(editor, [&](bool again) { editor.DoAgain(again); });
					if (!rows.empty())
					{
						auto& field = rows[engine() % rows.size()].fields[0];
						if (field.kind == Property::Kind::Number)
							field.set(std::clamp(double(engine() % 5) - 1.0, field.min, field.max), false);
						else if (field.kind == Property::Kind::Check)
							field.set(!std::get<bool>(field.value), false);
						else
							field.set(field.choices[engine() % field.choices.size()].value, false);
						ASSERT_EQ(EditMesh::From(bench.Mesh()).Check(), "") << name;
						ASSERT_TRUE(editor.Parts()->Fits(bench.Mesh())) << name;
					}
				}
				if (editor.Map().State() == state)
					continue;
				const auto after = bench.Mesh();
				ASSERT_TRUE(editor.commands.Run("edit.undo"));
				ExpectSame(bench.Mesh(), was);
				ASSERT_EQ(editor.ObjectCount(), count) << name;
				ASSERT_TRUE(*editor.Parts() == parts) << name;
				ASSERT_TRUE(editor.commands.Run("edit.redo"));
				ExpectSame(bench.Mesh(), after);
				ASSERT_FALSE(::testing::Test::HasFailure()) << name;
			}
		}
	}
}
