#include "bench.h"
#include "editor/bounds.h"
#include "editor/edit_mesh.h"
#include "editor/mesh_surface.h"
#include "editor_qt/logic/gizmo.h"
#include "editor_qt/logic/motion.h"
#include "editor_qt/logic/pages.h"
#include "editor_qt/logic/texture_lock.h"
#include "editor_qt/logic/transform.h"
#include "editor/pick.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>

namespace gmx::editor
{
	namespace
	{
		const hammermesh::MeshData& MeshIn(const Object& object) { return *std::get<MeshPtr>(object.shape); }

		Vector3d CornerIn(const Object& object, std::uint32_t corner)
		{
			const auto& mesh = MeshIn(object);
			const auto& at = mesh.positions[mesh.cornerVerts[corner]];
			return math::VectorTransform(Vector3d{at.x, at.y, at.z}, MatrixOf(object.placement));
		}

		std::pair<double, double> TexelIn(const Object& object, std::uint32_t face, const Vector3d& world)
		{
			const auto own = math::VectorTransform(world, InverseOf(object.placement));
			double u = 0.0, v = 0.0;
			hammermesh::BrushTexel(MeshIn(object).Mapping(face), &own.x, u, v);
			return {u, v};
		}

		/// Texture coordinates of every corner of a box's faces
		std::vector<std::pair<double, double>> TexelsOf(const Object& object)
		{
			std::vector<std::pair<double, double>> texels;
			for (std::uint32_t face = 0; face < MeshIn(object).FaceCount(); ++face)
			{
				for (std::uint32_t i = 0; i < 4; ++i)
					texels.push_back(TexelIn(object, face, CornerIn(object, MeshIn(object).FaceStart(face) + i)));
			}
			return texels;
		}

		void ExpectSame(const std::vector<std::pair<double, double>>& a, const std::vector<std::pair<double, double>>& b, double near = 0.01)
		{
			ASSERT_EQ(a.size(), b.size());
			for (std::size_t i = 0; i < a.size(); ++i)
			{
				EXPECT_NEAR(a[i].first, b[i].first, near) << i;
				EXPECT_NEAR(a[i].second, b[i].second, near) << i;
			}
		}

		/// Out of the box, for each face
		bool FacesOut(const Object& object)
		{
			const auto& mesh = MeshIn(object);
			const auto middle = OwnBoundsOf(object).Centre();
			for (std::uint32_t face = 0; face < mesh.FaceCount(); ++face)
			{
				const auto& at = mesh.positions[mesh.cornerVerts[mesh.FaceStart(face)]];
				if (Dot(FaceNormal(mesh, face), Vector3d{at.x, at.y, at.z} - middle) <= 0.0)
					return false;
			}
			return true;
		}

		void SelectParts(Editor& editor, PartKind kind, std::initializer_list<std::uint32_t> which)
		{
			auto parts = MeshParts::Of(*editor.EditedMesh(), kind);
			for (const auto each : which)
				parts.Own()[each] = 1;
			parts.Follow(*editor.EditedMesh());
			editor.SetParts(std::move(parts));
		}

		/// A square of quads, 16 units each
		MeshPtr Sheet(std::uint32_t across)
		{
			EditMesh mesh;
			std::vector<std::uint32_t> vertices;
			for (std::uint32_t y = 0; y <= across; ++y)
			{
				for (std::uint32_t x = 0; x <= across; ++x)
					vertices.push_back(mesh.AddVertex({x * 16.0, y * 16.0, 0.0}));
			}
			for (std::uint32_t y = 0; y < across; ++y)
			{
				for (std::uint32_t x = 0; x < across; ++x)
				{
					const auto first = y * (across + 1) + x;
					mesh.AddFace(std::array{vertices[first], vertices[first + across + 1], vertices[first + across + 2], vertices[first + 1]});
				}
			}
			return std::make_shared<const hammermesh::MeshData>(mesh.To());
		}
	}

	TEST(EditorMotion, AnglesComeBack)
	{
		for (const Vector3d angles : {Vector3d{0, 0, 0}, Vector3d{30, 40, 50}, Vector3d{-80, 170, -120}, Vector3d{90, 0, 0}, Vector3d{-90, 45, 0}, Vector3d{0, 90, 180}})
		{
			const auto matrix = MatrixOf({{}, angles, {1, 1, 1}});
			const auto again = MatrixOf({{}, AnglesOf(matrix), {1, 1, 1}});
			for (int i = 0; i < 3; ++i)
				ExpectNear(again.Column(i), matrix.Column(i), 1.0e-9);
		}
		EXPECT_EQ(AnglesOf(MatrixOf({{}, {0, 90, 0}, {1, 1, 1}})), (Vector3d{0, 90, 0}));
	}

	TEST(EditorMotion, PlacementsGoAsTheirPointsDo)
	{
		const Placement placement{{100, -50, 20}, {20, 35, -70}, {1, 2, 0.5}};
		const Vector3d pivot{10, 20, 30};
		const auto own = AxesOf(placement);
		const auto diagonal = math::Normalized(Vector3d{1, 1, 1});
		for (const auto& motion : {Motion::Move({1, 2, 3}), Motion::Turn(pivot, diagonal, 130.0), Motion::Turn(pivot, {0, 0, 1}, -90.0), Motion::Scale(pivot, WorldAxes, {2, 2, 2}),
				 Motion::Scale(pivot, own, {3, 1, 0.5}), Motion::Scale(pivot, own, {-1, 2, 1}), Motion::Scale(pivot, WorldAxes, {-1, 1, 1}), Motion::Scale(pivot, WorldAxes, {-1, -1, 1}),
				 Motion::Scale(pivot, WorldAxes, {-2, -2, -2})})
		{
			const auto matrix = MatrixOf(placement), moved = MatrixOf(motion.Of(placement, true));
			for (const Vector3d point : {Vector3d{0, 0, 0}, Vector3d{8, 0, 0}, Vector3d{0, 8, 0}, Vector3d{0, 0, 8}})
				ExpectNear(math::VectorTransform(point, moved), motion.At().Of(math::VectorTransform(point, matrix)), 1.0e-6);
		}
		// what can't be scaled only moves
		const auto stays = Motion::Scale(pivot, WorldAxes, {2, 2, 2}).Of(placement, false);
		EXPECT_EQ(stays.scale, placement.scale);
		EXPECT_EQ(stays.angles, placement.angles);
		ExpectNear(stays.origin, {190, -120, 10});
	}

	TEST(EditorTransform, TurnsByTypedDegrees)
	{
		Bench bench;
		bench.Type("object.rotate", {"Z", "9", "0"});
		EXPECT_EQ(bench.Get(bench.a).placement.angles, (Vector3d{0, 90, 0}));
		EXPECT_EQ(bench.At(bench.a), Vector3d{});
		bench.editor.commands.Run("edit.undo");
		EXPECT_EQ(bench.Get(bench.a).placement.angles, Vector3d{});
		bench.editor.commands.Run("edit.redo");
		EXPECT_EQ(bench.Get(bench.a).placement.angles, (Vector3d{0, 90, 0}));
	}

	TEST(EditorTransform, TurnsWithTheMouseBySteps)
	{
		Bench bench;
		bench.editor.pointer = {&bench.view, 100, 0};
		bench.editor.commands.Run("object.rotate");
		// down is clockwise from the right, around the way it's looked
		bench.Mouse(Kind::Move, 100, 80);
		const auto carried = *bench.editor.Carried();
		ExpectNear(math::VectorTransform(Vector3d{100, 0, 0}, carried), {100 * std::cos(math::DegToRad(45)), 0, -100 * std::sin(math::DegToRad(45))});
		bench.Mouse(Kind::Move, 100, 85, Button::None, false, true);
		bench.Mouse(Kind::Press, 100, 85, Button::Left);
		// front view looks along Y
		EXPECT_NEAR(std::abs(bench.Get(bench.a).placement.angles.x), 40.0, 1.0e-6);
		EXPECT_EQ(bench.editor.Last()->Name(), "Rotate");
	}

	TEST(EditorTransform, SwitchesAndCancels)
	{
		Bench bench;
		const auto state = bench.editor.Map().State();
		bench.editor.commands.Run("object.move");
		bench.Mouse(Kind::Move, 64, 0);
		bench.Press("R");
		bench.Press("X");
		bench.Press("3");
		bench.Press("0");
		ExpectNear(bench.ShownAt(bench.a), {});
		bench.Press("R");
		bench.Press("S");
		bench.Press("2");
		const auto shown = bench.editor.ShownActive();
		ExpectNear(shown->placement.scale, {2, 2, 2});
		bench.Mouse(Kind::Press, 0, 0, Button::Right);
		EXPECT_EQ(bench.editor.Map().State(), state);
		EXPECT_EQ(bench.Get(bench.a).placement, Placement{});
	}

	TEST(EditorTransform, ScalesASideOntoTheGrid)
	{
		Bench bench;
		bench.editor.pointer = {&bench.view, 100, 0};
		bench.editor.commands.Run("object.scale");
		bench.Press("X");
		bench.Mouse(Kind::Move, 160, 0);
		bench.Mouse(Kind::Press, 160, 0, Button::Left);
		// 51.2 without the grid
		ExpectNear(BoundsOf(bench.Get(bench.a)).high, {48, 32, 32});
		// over to the other side
		bench.editor.commands.Run("edit.undo");
		bench.editor.commands.Run("object.scale");
		bench.Press("X");
		bench.Press("-");
		bench.Press("1");
		bench.Press("Enter");
		EXPECT_EQ(bench.Get(bench.a).placement.scale, (Vector3d{-1, 1, 1}));
	}

	TEST(EditorTransform, PivotsAndOwnAxes)
	{
		Bench bench;
		auto& editor = bench.editor;
		editor.Select(bench.b, true);
		editor.pivot = pivots::Individual;
		bench.Type("object.rotate", {"Z", "9", "0"});
		EXPECT_EQ(bench.At(bench.b), (Vector3d{4096, 0, 0}));
		EXPECT_EQ(bench.Get(bench.b).placement.angles, (Vector3d{0, 90, 0}));
		editor.pivot = pivots::Active;
		bench.Type("object.rotate", {"Z", "9", "0"});
		EXPECT_EQ(bench.At(bench.b), (Vector3d{4096, 0, 0}));
		ExpectNear(bench.At(bench.a), {4096, -4096, 0});
		editor.pivot = pivots::Cursor;
		editor.cursor = {4096, 0, 64};
		bench.Type("object.scale", {"2"});
		ExpectNear(bench.At(bench.b), {4096, 0, -64});
		// each its own way
		editor.ChangeObject("Turn", false, bench.a, [](Object& object) { object.placement = {}; });
		editor.ChangeObject("Turn", false, bench.b, [](Object& object) { object.placement = {{4096, 0, 0}, {0, 90, 0}, {1, 1, 1}}; });
		bench.Type("object.move", {"X", "X", "8"});
		ExpectNear(bench.At(bench.a), {8, 0, 0});
		ExpectNear(bench.At(bench.b), {4096, 8, 0});
	}

	TEST(EditorTransform, PointEntitiesKeepTheirSize)
	{
		Bench bench;
		Object light;
		light.id = Id::New();
		light.placement.origin = {64, 0, 0};
		light.entity = std::make_shared<const Entity>(Entity{"light", {}, {}});
		bench.editor.Map().Do("Add", [&](Document::Draft& draft) { draft.Put(light); });
		bench.editor.Select(light.id, true);
		bench.editor.pivot = pivots::Cursor;
		bench.Type("object.scale", {"2"});
		EXPECT_EQ(bench.At(light.id), (Vector3d{128, 0, 0}));
		EXPECT_EQ(bench.Get(light.id).placement.scale, (Vector3d{1, 1, 1}));
		EXPECT_EQ(bench.Get(bench.a).placement.scale, (Vector3d{2, 2, 2}));
	}

	TEST(EditorTransform, ModelsScaleAsAWhole)
	{
		Bench bench;
		auto& editor = bench.editor;
		EntityInfo info;
		info.classname = "prop_physics";
		info.keys.push_back({.name = "modelscale"});
		editor.entities.Add(std::move(info));
		Object prop;
		prop.id = Id::New();
		prop.entity = std::make_shared<const Entity>(Entity{"prop_physics", {}, {}});
		editor.Map().Do("Add", [&](Document::Draft& draft) { draft.Put(prop); });
		editor.Select(prop.id, false);
		bench.Type("object.scale", {"X", "8"});
		ExpectNear(bench.Get(prop.id).placement.scale, {2, 2, 2});
		editor.ChangeObject("Key", false, prop.id, [](Object& object) {
			object.placement.scale = {1, 1, 1};
			object.entity = std::make_shared<const Entity>(Entity{"prop_physics", {{"modelscale", "1.5"}}, {}});
		});
		bench.Type("object.scale", {"2"});
		EXPECT_EQ(bench.Get(prop.id).placement.scale, (Vector3d{1, 1, 1}));
		EXPECT_EQ(bench.Get(prop.id).entity->settings[0].second.Str(), "3");
		// never quite flat
		editor.Select(bench.a, false);
		bench.Type("object.scale", {"Z", "0"});
		EXPECT_EQ(bench.Get(bench.a).placement.scale.z, 0.001);
	}

	TEST(EditorTransform, TextureLockInObjectMode)
	{
		for (const Vector3d at : {Vector3d{}, Vector3d{1000000, -1000000, 1000}})
		{
			Bench bench(at);
			const auto before = bench.Get(bench.a);
			bench.Type("object.move", {"X", "2", "4"});
			ExpectSame(TexelsOf(bench.Get(bench.a)), TexelsOf(before));
			bench.editor.commands.Run("edit.undo");
			bench.editor.textureLock = false;
			bench.Type("object.move", {"X", "2", "4"});
			// at a place in the world it's what it was
			const auto after = bench.Get(bench.a);
			for (std::uint32_t face = 0; face < 6; ++face)
			{
				const auto place = CornerIn(after, MeshIn(after).FaceStart(face));
				const auto now = TexelIn(after, face, place), was = TexelIn(before, face, place);
				EXPECT_NEAR(now.first, was.first, 0.01);
				EXPECT_NEAR(now.second, was.second, 0.01);
			}
			// turned over it still lies flat on its faces
			bench.Type("object.rotate", {"X", "9", "0"});
			const auto turned = bench.Get(bench.a);
			for (std::uint32_t face = 0; face < 6; ++face)
			{
				const auto first = MeshIn(turned).FaceStart(face);
				const auto a = TexelIn(turned, face, CornerIn(turned, first)), b = TexelIn(turned, face, CornerIn(turned, first + 2));
				EXPECT_NEAR(std::abs(a.first - b.first), 256.0, 0.05);
				EXPECT_NEAR(std::abs(a.second - b.second), 256.0, 0.05);
			}
		}
	}

	TEST(EditorTransform, TextureLockOnFaces)
	{
		for (const bool lock : {true, false})
		{
			Bench bench;
			auto& editor = bench.editor;
			editor.textureLock = lock;
			editor.SetMode(Mode::Edit);
			SelectParts(editor, PartKind::Faces, {4});
			const auto before = bench.Get(bench.a);
			bench.Type("object.move", {"X", "2", "4"});
			const auto after = bench.Get(bench.a);
			const auto first = MeshIn(after).FaceStart(4);
			const auto was = TexelIn(before, 4, CornerIn(before, first)), now = TexelIn(after, 4, CornerIn(after, first));
			EXPECT_NEAR(std::abs(now.first - was.first), lock ? 0.0 : 96.0, 0.01);
			// one it only pulls at is left alone
			EXPECT_TRUE(MeshIn(after).Mapping(0) == MeshIn(before).Mapping(0));
			editor.commands.Run("mesh.select_all");
			const auto whole = TexelsOf(bench.Get(bench.a));
			bench.Type("object.rotate", {"Y", "3", "0"});
			if (lock)
				ExpectSame(TexelsOf(bench.Get(bench.a)), whole);
		}
	}

	TEST(EditorTransform, MirrorsFacesOutwards)
	{
		Bench bench;
		auto& editor = bench.editor;
		bench.Type("object.mirror", {"X"});
		EXPECT_EQ(bench.Get(bench.a).placement.scale, (Vector3d{-1, 1, 1}));
		editor.commands.Run("edit.undo");
		editor.SetMode(Mode::Edit);
		editor.commands.Run("mesh.select_all");
		const auto before = bench.Get(bench.a);
		ASSERT_TRUE(FacesOut(before));
		for (const auto* axis : {"X", "Shift X", "Z"})
		{
			bench.Type("object.mirror", {axis});
			EXPECT_TRUE(FacesOut(bench.Get(bench.a)));
			auto mesh = EditMesh::From(MeshIn(bench.Get(bench.a)));
			EXPECT_EQ(mesh.Check(), "");
			EXPECT_EQ(mesh.LeftOut(), 0u);
			EXPECT_EQ(editor.Parts()->Count(), 8u);
		}
		editor.commands.Run("edit.undo");
		editor.commands.Run("edit.undo");
		editor.commands.Run("edit.undo");
		EXPECT_TRUE(std::get<MeshPtr>(bench.Get(bench.a).shape) == std::get<MeshPtr>(before.shape));
	}

	TEST(EditorTransform, DuplicatesThenMoves)
	{
		Bench bench;
		auto& editor = bench.editor;
		editor.commands.Run("object.duplicate");
		bench.Mouse(Kind::Move, 64, 0);
		EXPECT_EQ(editor.ObjectCount(), 2u);
		bench.Mouse(Kind::Press, 64, 0, Button::Left);
		EXPECT_EQ(editor.ObjectCount(), 3u);
		EXPECT_EQ(bench.At(bench.a), Vector3d{});
		const auto copy = editor.selection.Active();
		EXPECT_NE(copy, bench.a);
		EXPECT_EQ(editor.selection.Size(), 1u);
		EXPECT_EQ(bench.At(copy), (Vector3d{64, 0, 0}));
		// the same copy, elsewhere
		editor.Last()->Settings(editor, [&](bool again) { editor.DoAgain(again); })[2].fields[0].set(16.0, false);
		EXPECT_EQ(editor.selection.Active(), copy);
		EXPECT_EQ(bench.At(copy), (Vector3d{64, 0, 16}));
		editor.commands.Run("edit.undo");
		EXPECT_EQ(editor.ObjectCount(), 2u);
		EXPECT_EQ(editor.selection.Active(), bench.a);
		editor.commands.Run("edit.redo");
		EXPECT_EQ(editor.ObjectCount(), 3u);
		EXPECT_EQ(editor.selection.Active(), copy);
		editor.commands.Run("edit.undo");
		// Esc leaves nothing
		const auto state = editor.Map().State();
		editor.commands.Run("object.duplicate");
		bench.Mouse(Kind::Move, 64, 0);
		bench.Press("Esc");
		EXPECT_EQ(editor.Map().State(), state);
	}

	TEST(EditorTransform, ShowsBothWhileDuplicating)
	{
		Bench bench;
		auto& editor = bench.editor;
		editor.commands.Run("object.duplicate");
		bench.Mouse(Kind::Move, 200, 0);
		auto boxes = BoxesIn(editor, bench.view.camera, Shading::Wireframe, 1000, 1000);
		ASSERT_EQ(boxes.size(), 2u);
		std::ranges::sort(boxes, {}, [](const ShapeBox& box) { return box.middle.x; });
		EXPECT_EQ(boxes[0].middle.x, 0.0);
		EXPECT_FALSE(boxes[0].selected);
		EXPECT_EQ(boxes[1].middle.x, 200.0);
		EXPECT_TRUE(boxes[1].selected);
	}

	TEST(EditorTransform, DuplicatesParts)
	{
		Bench bench;
		auto& editor = bench.editor;
		editor.SetMode(Mode::Edit);
		SelectParts(editor, PartKind::Faces, {4});
		bench.Type("mesh.duplicate", {"Z", "8"});
		const auto& mesh = MeshIn(bench.Get(bench.a));
		EXPECT_EQ(mesh.FaceCount(), 7u);
		EXPECT_EQ(mesh.VertexCount(), 12u);
		EXPECT_EQ(editor.Parts()->Count(), 1u);
		EXPECT_EQ(OwnBoundsOf(bench.Get(bench.a)).high.z, 40.0);
		EXPECT_EQ(editor.Map().NextUndo()->name, "Duplicate");
		editor.commands.Run("edit.undo");
		EXPECT_EQ(MeshIn(bench.Get(bench.a)).FaceCount(), 6u);
	}

	TEST(EditorTransform, NothingSelectedDoesNothing)
	{
		Bench bench;
		auto& editor = bench.editor;
		editor.Select({}, false);
		for (const auto* command : {"object.move", "object.rotate", "object.scale", "object.mirror", "object.duplicate", "mesh.duplicate"})
			EXPECT_FALSE(editor.commands.Run(command)) << command;
		editor.Select(bench.a, false);
		editor.SetMode(Mode::Edit);
		EXPECT_FALSE(editor.commands.Run("object.move"));
		editor.ChangeObject("Lock", false, bench.a, [](Object& object) { object.locked = true; });
		editor.SetMode(Mode::Object);
		editor.commands.Run("object.move");
		EXPECT_FALSE(editor.Running());
		EXPECT_EQ(editor.Map().NextUndo()->name, "Lock");
	}

	TEST(EditorTransform, FarOutItStaysOnTheGrid)
	{
		Bench bench({1000000, -1000000, 1000000});
		auto& editor = bench.editor;
		editor.SetMode(Mode::Edit);
		SelectParts(editor, PartKind::Faces, {4});
		bench.Type("object.move", {"Z", "8"});
		EXPECT_EQ(BoundsOf(bench.Get(bench.a)).high.z, 1000040.0);
		editor.commands.Run("mesh.select_all");
		for (int i = 0; i < 4; ++i)
			bench.Type("object.rotate", {"Z", "9", "0"});
		const auto box = BoundsOf(bench.Get(bench.a));
		EXPECT_EQ(box.low, (Vector3d{999968, -1000032, 999968}));
		EXPECT_EQ(box.high, (Vector3d{1000032, -999968, 1000040}));
	}

	TEST(EditorTransform, MiddleMousePicksAnAxis)
	{
		Bench bench;
		bench.editor.commands.Run("object.move");
		bench.Mouse(Kind::Move, 40, 8);
		bench.Mouse(Kind::Press, 40, 8, Button::Middle);
		bench.Mouse(Kind::Move, 48, 12);
		ExpectNear(bench.ShownAt(bench.a), {48, 0, 0});
		bench.Mouse(Kind::Move, 12, -48);
		ExpectNear(bench.ShownAt(bench.a), {0, 0, 48});
		bench.Mouse(Kind::Release, 12, -48, Button::Middle);
		bench.Mouse(Kind::Move, 60, -48);
		ExpectNear(bench.ShownAt(bench.a), {0, 0, 48});
		EXPECT_TRUE(bench.editor.Running());
	}

	TEST(EditorTransform, ProportionalFallsOff)
	{
		Bench bench;
		auto& editor = bench.editor;
		editor.ChangeObject("Sheet", false, bench.a, [](Object& object) { object.shape = Sheet(8); });
		editor.SetMode(Mode::Edit);
		SelectParts(editor, PartKind::Vertices, {40});
		editor.proportional = {true, false, Proportional::Falloff::Linear, 32.0};
		bench.Type("object.move", {"Z", "8"});
		const auto high = [&](std::uint32_t vertex) { return MeshIn(bench.Get(bench.a)).positions[vertex].z; };
		EXPECT_EQ(high(40), 8.0);
		EXPECT_NEAR(high(41), 4.0, 1.0e-5);
		EXPECT_NEAR(high(50), 8.0 * (1.0 - std::sqrt(0.5)), 1.0e-5);
		EXPECT_EQ(high(42), 0.0);
		editor.commands.Run("edit.undo");
		// the wheel makes it bigger, downwards as in Blender
		editor.commands.Run("object.move");
		bench.Press("Z");
		bench.Press("8");
		OperationInput wheel;
		wheel.kind = Kind::Wheel;
		wheel.at = editor.pointer;
		wheel.notches = -1.0;
		EXPECT_TRUE(editor.Input(wheel));
		EXPECT_NEAR(editor.proportional.size, 35.2, 1.0e-9);
		bench.Press("O");
		EXPECT_FALSE(editor.Input(wheel));
		bench.Press("Enter");
		EXPECT_EQ(high(41), 0.0);
	}

	TEST(EditorTransform, DISABLED_ManyObjects)
	{
		Bench bench;
		auto& editor = bench.editor;
		editor.Map().Do("Add", [&](Document::Draft& draft) {
			const auto shape = bench.Get(bench.a).shape;
			for (int i = 0; i < 100000; ++i)
			{
				auto box = BoxAt({(i % 300) * 128.0, 512.0 + i / 300 * 128.0, 0}, "box");
				box.shape = shape;
				draft.Put(std::move(box));
			}
		});
		editor.commands.Run("select.all");
		auto time = [from = std::chrono::steady_clock::now()](const char* what) mutable {
			const auto now = std::chrono::steady_clock::now();
			std::printf("%s: %.1f ms\n", what, std::chrono::duration<double, std::milli>(now - from).count());
			from = std::chrono::steady_clock::now();
		};
		time("made");
		editor.commands.Run("object.rotate");
		time("started");
		editor.UpdateStage();
		time("shown");
		bench.Mouse(Kind::Move, 400, 400, Button::None, true);
		time("moved");
		bench.Mouse(Kind::Move, 300, 480, Button::None, true);
		time("moved");
		bench.Press("Enter");
		time("done");
		editor.commands.Run("edit.undo");
		time("undone");
		editor.pivot = pivots::Individual;
		editor.commands.Run("object.rotate");
		time("started");
		bench.Mouse(Kind::Move, 400, 400, Button::None, true);
		time("moved each");
		bench.Mouse(Kind::Move, 300, 480, Button::None, true);
		time("moved each");
		bench.Press("Esc");
		time("cancelled");
	}

	TEST(EditorProportional, SettingsChangeItAfter)
	{
		Bench bench;
		auto& editor = bench.editor;
		editor.ChangeObject("Sheet", false, bench.a, [](Object& object) { object.shape = Sheet(8); });
		editor.SetMode(Mode::Edit);
		SelectParts(editor, PartKind::Vertices, {40});
		bench.Type("object.move", {"Z", "8"});
		const auto high = [&] { return MeshIn(bench.Get(bench.a)).positions[41].z; };
		const auto rows = [&] { return editor.Last()->Settings(editor, [&](bool again) { editor.DoAgain(again); }); };
		EXPECT_EQ(high(), 0.0);
		ASSERT_EQ(rows().size(), 5u);
		rows()[4].fields[0].set(std::string("Constant"), false);
		EXPECT_EQ(high(), 8.0);
		ASSERT_EQ(rows().size(), 7u);
		rows()[5].fields[0].set(8.0, false);
		EXPECT_EQ(high(), 0.0);
		rows()[6].fields[0].set(true, false);
		rows()[5].fields[0].set(17.0, false);
		EXPECT_EQ(high(), 8.0);
		editor.commands.Run("edit.undo");
		EXPECT_EQ(high(), 0.0);
		EXPECT_EQ(MeshIn(bench.Get(bench.a)).positions[40].z, 0.0);
	}

	TEST(EditorProportional, DISABLED_Speed)
	{
		Bench bench;
		auto& editor = bench.editor;
		editor.ChangeObject("Sheet", false, bench.a, [](Object& object) { object.shape = Sheet(316); });
		editor.SetMode(Mode::Edit);
		SelectParts(editor, PartKind::Vertices, {50000, 50001, 50002});
		for (const bool connected : {false, true})
		{
			editor.proportional = {true, connected, Proportional::Falloff::Smooth, 2000.0};
			editor.commands.Run(connected ? "object.rotate" : "object.move");
			for (int i = 0; i < 4; ++i)
			{
				const auto from = std::chrono::steady_clock::now();
				bench.Mouse(Kind::Move, 100.0 + i * 50.0, 80.0 * i, Button::None, true);
				std::printf("%s %d: %.1f ms\n", connected ? "connected" : "free", i, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count());
			}
			bench.Press("Esc");
		}
	}

	TEST(EditorProportional, ConnectedGoesAlongTheMesh)
	{
		const auto sheet = Sheet(20);
		auto parts = MeshParts::Of(*sheet, PartKind::Vertices);
		parts.vertices[0] = 1;
		const auto flat = math::Matrix3x4d::Identity();
		for (const auto& reach : ReachFrom(*sheet, parts, flat, true))
		{
			const auto& at = sheet->positions[reach.vertex];
			EXPECT_NEAR(reach.distance, std::hypot(at.x, at.y), std::hypot(at.x, at.y) * 0.02) << reach.vertex;
		}
		// two boxes that don't touch
		auto mesh = EditMesh::From(*BoxMesh({0, 0, 0}, {8, 8, 8}, {"a"}));
		mesh.Duplicate({{0, 1, 2, 3, 4, 5, 6, 7}, {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11}, {0, 1, 2, 3, 4, 5}});
		const auto both = mesh.To();
		auto one = MeshParts::Of(both, PartKind::Vertices);
		one.vertices[0] = 1;
		EXPECT_EQ(ReachFrom(both, one, flat, true).size(), 7u);
		EXPECT_EQ(ReachFrom(both, one, flat, false).size(), 15u);
		// hidden ones stay
		auto hidden = both;
		hidden.SetVertexHidden(5, true);
		EXPECT_EQ(ReachFrom(hidden, one, flat, false).size(), 14u);
	}

	TEST(EditorGizmo, ArrowsMoveAlongTheirAxes)
	{
		Bench bench;
		auto& editor = bench.editor;
		auto& gizmo = *editor.handles.back();
		EXPECT_FALSE(gizmo.Hover(editor, {&bench.view, 60, 0}));
		editor.commands.Run("tool.move");
		EXPECT_TRUE(gizmo.Hover(editor, {&bench.view, 60, 2}));
		EXPECT_FALSE(gizmo.Hover(editor, {&bench.view, 60, 60}));
		editor.pointer = {&bench.view, 60, 2};
		editor.Start(gizmo.Grab(editor, editor.pointer), true);
		bench.Mouse(Kind::Move, 100, 50);
		ExpectNear(bench.ShownAt(bench.a), {40, 0, 0});
		bench.Mouse(Kind::Release, 100, 50, Button::Left);
		ExpectNear(bench.At(bench.a), {40, 0, 0});
		EXPECT_FALSE(editor.Running());
		// only clicked
		const auto state = editor.Map().State();
		editor.pointer = {&bench.view, 100, 2};
		editor.Start(gizmo.Grab(editor, editor.pointer), true);
		bench.Mouse(Kind::Release, 100, 2, Button::Left);
		EXPECT_EQ(editor.Map().State(), state);
		ViewShapes shapes;
		gizmo.Draw(editor, bench.view, {}, shapes);
		EXPECT_FALSE(shapes.flat.empty());
	}

	TEST(EditorGizmo, BoxesAndRings)
	{
		Bench bench;
		auto& editor = bench.editor;
		auto& gizmo = *editor.handles.back();
		editor.commands.Run("tool.scale");
		editor.pointer = {&bench.view, 90, 0};
		editor.Start(gizmo.Grab(editor, editor.pointer), true);
		bench.Mouse(Kind::Move, 180, 30);
		bench.Mouse(Kind::Release, 180, 30, Button::Left);
		ExpectNear(bench.Get(bench.a).placement.scale, {2, 1, 1});
		editor.commands.Run("edit.undo");
		editor.commands.Run("tool.rotate");
		// Y's is the one seen whole from the front
		const double side = 90.0 * std::sqrt(0.5);
		editor.pointer = {&bench.view, side, -side};
		editor.Start(gizmo.Grab(editor, editor.pointer), true);
		bench.Mouse(Kind::Move, side, side);
		bench.Mouse(Kind::Release, side, side, Button::Left);
		EXPECT_NEAR(std::abs(bench.Get(bench.a).placement.angles.x), 90.0, 1.0e-6);
	}

	TEST(EditorSidebar, ShowsWhatsDragged)
	{
		Bench bench;
		auto& editor = bench.editor;
		editor.commands.Run("object.move");
		OperationInput input;
		input.at = {&bench.view, 40, 0};
		editor.Input(input);
		auto panels = SidebarPanels(editor, bench.view, 0);
		EXPECT_EQ(panels[0].rows[0].fields[0].Number(), 40.0);
		bench.Press("Esc");
		editor.SetMode(Mode::Edit);
		EXPECT_TRUE(SidebarPanels(editor, bench.view, 0).empty());
		SelectParts(editor, PartKind::Faces, {4});
		panels = SidebarPanels(editor, bench.view, 0);
		EXPECT_EQ(panels[0].rows[0].label, "Median");
		EXPECT_EQ(panels[0].rows[0].fields[2].Number(), 32.0);
		panels[0].rows[0].fields[2].set(48.0, false);
		EXPECT_EQ(OwnBoundsOf(bench.Get(bench.a)).high.z, 48.0);
	}

	TEST(EditorCursor, GoesWhereItsPut)
	{
		Bench bench;
		auto& editor = bench.editor;
		bench.view.camera.orthographic = false;
		bench.view.camera.distance = 500.0;
		const auto click = [&](const Pointer& at) { return std::ranges::any_of(editor.rightClicks, [&](const auto& clicked) { return clicked(at); }); };
		EXPECT_FALSE(click({&bench.view, 0, 0}));
		EXPECT_TRUE(click({&bench.view, 0, 0, false, true}));
		ExpectNear(editor.cursor, {0, -32, 0});
		// as deep as it is where there's nothing
		PlaceCursor(editor, {&bench.view, 400, 0});
		EXPECT_NEAR(editor.cursor.y, -32.0, 1.0e-6);
		EXPECT_GT(editor.cursor.x, 32.0);
	}

	TEST(EditorTransform, HugeThingsGoWithTheMouse)
	{
		Bench bench;
		auto& editor = bench.editor;
		editor.snap = false;
		// its middle is far behind what's looked at
		editor.ChangeObject("Big", false, bench.a, [](Object& object) { object.placement.origin = {0, 10000000, 0}; object.placement.scale = {300000, 312499, 300000}; });
		bench.view.camera.orthographic = false;
		bench.view.camera.distance = 1000.0;
		editor.pointer = {&bench.view, 0, 0};
		const auto from = PickOn(editor.Map().Objects().Find(bench.a), bench.view.camera.RayAt(0, 0, 1000));
		ASSERT_TRUE(from);
		editor.commands.Run("object.move");
		bench.Mouse(Kind::Move, 100, 0);
		const auto to = bench.view.camera.See(from->point + editor.Carried()->Origin(), 1000);
		EXPECT_NEAR(to.x, 100.0, 0.1);
		EXPECT_LT(Length(editor.Carried()->Origin()), 1000.0);
	}

	TEST(EditorTransform, StaysInsideTheMap)
	{
		constexpr double farthest = FarthestPlace;
		Bench bench;
		auto& editor = bench.editor;
		editor.Select(bench.b, true);
		// both stop where the first one ends, as far apart as before
		editor.MoveSelected({3.0e9, 0, 0}, false);
		EXPECT_NEAR(bench.At(bench.b).x, farthest, 1.0e-3);
		EXPECT_NEAR(bench.At(bench.b).x - bench.At(bench.a).x, 4096.0, 1.0e-6);
		editor.commands.Run("edit.undo");
		editor.commands.Run("object.scale");
		for (const char* key : {"9", "9", "9", "9", "9", "9"})
			bench.Press(key);
		bench.Press("Enter");
		for (const auto id : {bench.a, bench.b})
			EXPECT_LE(std::abs(bench.At(id).x), farthest);
		editor.commands.Run("edit.undo");

		editor.Select(bench.a, false);
		editor.SetMode(Mode::Edit);
		editor.commands.Run("mesh.select_all");
		editor.MoveSelected({0, -3.0e9, 0}, false);
		EXPECT_GE(BoundsOf(bench.Get(bench.a)).low.y, -farthest - 1.0e-3);
		EXPECT_NEAR(BoundsOf(bench.Get(bench.a)).Size().y, 64.0, 1.0e-3);
	}
}
