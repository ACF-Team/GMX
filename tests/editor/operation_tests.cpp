#include "editor/bounds.h"
#include "editor/mesh_parts.h"
#include "editor/mesh_surface.h"
#include "editor_qt/logic/live_meshes.h"
#include "editor_qt/logic/sample.h"
#include "editor_qt/logic/transform.h"
#include "gmx/math/transform.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

namespace gmx::editor
{
	namespace
	{
		using math::Vector3d;
		using Kind = OperationInput::Kind;
		using Button = OperationInput::Button;

		Object BoxAt(const Vector3d& at, const char* name)
		{
			Object object;
			object.id = Id::New();
			object.name = name;
			object.placement.origin = at;
			object.shape = BoxMesh({-32, -32, -32}, {32, 32, 32}, {"dev/dev_measuregeneric01"});
			return object;
		}

		/// Two boxes and a view from the front, a unit a pixel
		struct Bench
		{
			Editor editor;
			ViewState view;
			Id a, b;

			Bench()
			{
				auto one = BoxAt({0, 0, 0}, "a"), two = BoxAt({4096, 0, 0}, "b");
				a = one.id;
				b = two.id;
				editor.Map().Do("Add", [&](Document::Draft& draft) {
					draft.Put(one);
					draft.Put(two);
				});
				view.width = view.height = 1000;
				view.camera.LookFrom(Viewpoint::Front);
				view.camera.orthographic = true;
				view.camera.distance = view.camera.distance / view.camera.UnitsPerPixel(1000);
				editor.view = &view;
				editor.pointer = {&view, 0.0, 0.0};
				editor.Select(a, false);
			}

			Vector3d At(Id id) const { return editor.Map().Objects().Find(id)->placement.origin; }
			Vector3d ShownAt(Id id) const
			{
				const auto at = editor.Shown(id)->placement.origin;
				return editor.Carried() ? math::VectorTransform(at, *editor.Carried()) : at;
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
			void Press(const char* key)
			{
				OperationInput input;
				input.kind = Kind::Key;
				input.at = editor.pointer;
				input.key = *Key::Parse(key);
				editor.Input(input);
				editor.UpdateStage();
			}
		};

		void ExpectNear(const Vector3d& a, const Vector3d& b)
		{
			EXPECT_NEAR(a.x, b.x, 1.0e-6);
			EXPECT_NEAR(a.y, b.y, 1.0e-6);
			EXPECT_NEAR(a.z, b.z, 1.0e-6);
		}
	}

	TEST(EditorOperation, MovesWithTheMouse)
	{
		Bench bench;
		ASSERT_TRUE(bench.editor.commands.Run("object.move"));
		bench.Mouse(Kind::Move, 33, -14);
		ExpectNear(bench.ShownAt(bench.a), {32, 0, 16});
		// the map has none of it yet
		ExpectNear(bench.At(bench.a), {});
		bench.Mouse(Kind::Press, 33, -14, Button::Left);
		EXPECT_FALSE(bench.editor.Running());
		ExpectNear(bench.At(bench.a), {32, 0, 16});
		ExpectNear(bench.At(bench.b), {4096, 0, 0});
		bench.editor.commands.Run("edit.undo");
		ExpectNear(bench.At(bench.a), {});
	}

	TEST(EditorOperation, CancelLeavesNothing)
	{
		Bench bench;
		const auto state = bench.editor.Map().State();
		bench.editor.commands.Run("object.move");
		bench.Mouse(Kind::Move, 100, 0);
		bench.Press("Esc");
		EXPECT_FALSE(bench.editor.Running());
		EXPECT_EQ(bench.editor.Map().State(), state);
		ExpectNear(bench.ShownAt(bench.a), {});
		bench.editor.commands.Run("object.move");
		bench.Mouse(Kind::Move, 100, 0);
		bench.Mouse(Kind::Press, 100, 0, Button::Right);
		EXPECT_EQ(bench.editor.Map().State(), state);
	}

	TEST(EditorOperation, TakesAxesAndNumbers)
	{
		Bench bench;
		bench.editor.commands.Run("object.move");
		bench.Mouse(Kind::Move, 50, -50);
		bench.Press("X");
		ExpectNear(bench.ShownAt(bench.a), {48, 0, 0});
		bench.Press("Shift X");
		ExpectNear(bench.ShownAt(bench.a), {0, 0, 48});
		bench.Press("Z");
		for (const char* key : {"1", "2", ".", "5", "-"})
			bench.Press(key);
		ExpectNear(bench.ShownAt(bench.a), {0, 0, -12.5});
		bench.Press("Backspace");
		bench.Press("Backspace");
		ExpectNear(bench.ShownAt(bench.a), {0, 0, -12});
		bench.Press("Enter");
		ExpectNear(bench.At(bench.a), {0, 0, -12});
	}

	TEST(EditorOperation, MovesAlongGivenAxes)
	{
		Bench bench;
		const double half = std::sqrt(0.5);
		auto move = std::make_unique<MoveOperation>();
		move->SetAxes({Vector3d{0, 1, 0}, Vector3d{-half, 0, half}, Vector3d{half, 0, half}}, {});
		move->Lock().kind = AxisLock::Kind::Axis;
		move->Lock().axis = 2;
		auto* running = move.get();
		bench.editor.Start(std::move(move));
		bench.Mouse(Kind::Move, 30, -30);
		ExpectNear(running->By(), {0, 0, 40});
		ExpectNear(running->World(), {40 * half, 0, 40 * half});
		ExpectNear(bench.ShownAt(bench.a), running->World());
		// the world's from the first key on
		bench.Press("Z");
		ExpectNear(bench.ShownAt(bench.a), {0, 0, 32});
		bench.Press("Z");
		EXPECT_TRUE(running->Lock().local);
	}

	TEST(EditorOperation, SnapsOntoTheGridUnlessCtrl)
	{
		Bench bench;
		bench.editor.ChangeObject("Move", false, bench.a, [](Object& object) { object.placement.origin = {3, 0, 0}; });
		bench.editor.commands.Run("object.move");
		bench.Mouse(Kind::Move, 10, 0);
		ExpectNear(bench.ShownAt(bench.a), {16, 0, 0});
		bench.Mouse(Kind::Move, 10, 0, Button::None, true);
		ExpectNear(bench.ShownAt(bench.a), {13, 0, 0});
	}

	TEST(EditorOperation, SettingsChangeItInPlace)
	{
		Bench bench;
		bench.editor.MoveSelected({8, 0, 0}, false);
		auto* last = bench.editor.Last();
		ASSERT_TRUE(last);
		auto changed = [&](bool again) { bench.editor.DoAgain(again); };
		last->Settings(bench.editor, changed)[0].fields[0].set(40.0, false);
		ExpectNear(bench.At(bench.a), {40, 0, 0});
		// to nothing and back
		bench.editor.Last()->Settings(bench.editor, changed)[0].fields[0].set(0.0, false);
		ExpectNear(bench.At(bench.a), {});
		bench.editor.Last()->Settings(bench.editor, changed)[1].fields[0].set(24.0, false);
		ExpectNear(bench.At(bench.a), {0, 24, 0});
		bench.editor.commands.Run("edit.undo");
		ExpectNear(bench.At(bench.a), {});
		EXPECT_EQ(bench.editor.Map().NextUndo()->name, "Add");
		EXPECT_FALSE(bench.editor.Last());
	}

	TEST(EditorOperation, MovesPartsAndUndoesTheirSelection)
	{
		Bench bench;
		auto& editor = bench.editor;
		editor.SetMode(Mode::Edit);
		auto parts = *editor.Parts();
		parts.kind = PartKind::Faces;
		parts.Own()[4] = 1;
		parts.Follow(*editor.EditedMesh());
		EXPECT_EQ(parts.Vertices().size(), 4u);
		EXPECT_EQ(parts.Edges().size(), 4u);
		editor.SetParts(parts);
		editor.commands.Run("object.move");
		bench.Press("Z");
		bench.Press("8");
		EXPECT_EQ(OwnBoundsOf(*editor.Shown(bench.a)).high.z, 40.0);
		EXPECT_EQ(OwnBoundsOf(*editor.Map().Objects().Find(bench.a)).high.z, 32.0);
		bench.Press("Enter");
		EXPECT_EQ(OwnBoundsOf(*editor.Map().Objects().Find(bench.a)).high.z, 40.0);
		EXPECT_EQ(*editor.Parts(), parts);
		editor.commands.Run("mesh.select_none");
		EXPECT_TRUE(editor.Parts()->Empty());
		editor.commands.Run("edit.undo");
		EXPECT_EQ(OwnBoundsOf(*editor.Map().Objects().Find(bench.a)).high.z, 32.0);
		EXPECT_EQ(*editor.Parts(), parts);
	}

	TEST(EditorMeshParts, ConvertBetweenKinds)
	{
		const auto mesh = BoxMesh({0, 0, 0}, {1, 1, 1}, {"a"});
		auto parts = MeshParts::Of(*mesh, PartKind::Vertices);
		parts.vertices[0] = parts.vertices[1] = 1;
		parts.Follow(*mesh);
		EXPECT_EQ(parts.Edges().size(), 1u);
		EXPECT_TRUE(parts.Faces().empty());
		auto expanded = parts;
		expanded.SetKind(*mesh, PartKind::Faces, true);
		EXPECT_EQ(expanded.Faces().size(), 4u);
		parts.SetKind(*mesh, PartKind::Faces);
		EXPECT_TRUE(parts.Empty());
		parts.Invert(*mesh);
		EXPECT_EQ(parts.Vertices().size(), 8u);
	}

	TEST(EditorMeshSurface, FacesOutAndFlatOnABox)
	{
		const auto mesh = BoxMesh({-8, -8, -8}, {8, 8, 8}, {"a"});
		const MeshLinks links(*mesh);
		std::vector<std::uint32_t> faces{0, 1, 2, 3, 4, 5};
		math::Matrix3x4d mirrored = math::Matrix3x4d::Identity();
		mirrored.m[0][0] = -2.0;
		for (const auto* matrix : {static_cast<const math::Matrix3x4d*>(nullptr), static_cast<const math::Matrix3x4d*>(&mirrored)})
		{
			const auto parts = SurfaceOf(*mesh, links, faces, {}, matrix);
			ASSERT_EQ(parts.size(), 1u);
			ASSERT_EQ(parts[0].indices.size(), 36u);
			for (std::size_t i = 0; i < 36; i += 3)
			{
				Vector3d at[3], normal;
				for (std::size_t k = 0; k < 3; ++k)
				{
					const auto& vertex = parts[0].vertices[parts[0].indices[i + k]];
					at[k] = {vertex.place.x, vertex.place.y, vertex.place.z};
					normal = {vertex.normal.x, vertex.normal.y, vertex.normal.z};
				}
				// clockwise from outside
				EXPECT_GT(Dot(Cross(at[2] - at[0], at[1] - at[0]), normal), 0.0);
				EXPECT_GT(Dot(at[0], normal), 0.0);
				EXPECT_NEAR(std::max({std::abs(normal.x), std::abs(normal.y), std::abs(normal.z)}), 1.0, 1.0e-6);
			}
		}
	}

	namespace
	{
		class FakeTarget final : public MeshTarget
		{
		public:
			int MakePlace(const math::Matrix3x4d& matrix) override
			{
				places[++last] = matrix;
				return last;
			}
			void SetPlace(int place, const math::Matrix3x4d& matrix) override { places.at(place) = matrix; }
			void FreePlace(int place) override
			{
				EXPECT_TRUE(std::ranges::none_of(meshes, [&](const auto& mesh) { return mesh.second.place == place; }));
				EXPECT_EQ(places.erase(place), 1u);
			}
			int MakeMesh(int place, const Vector3d& corner, const std::string&, const SurfacePart& part) override
			{
				++made;
				meshes[++last] = {place, corner, part};
				return last;
			}
			void FreeMesh(int mesh) override { EXPECT_EQ(meshes.erase(mesh), 1u); }
			int MakeMarks(int, const Vector3d&, MarkKind, MarkLayer layer, std::span<const MeshMark> marked) override
			{
				marks[++last] = {layer, marked.size()};
				return last;
			}
			void FreeMarks(int which) override
			{
				if (which)
				{
					EXPECT_EQ(marks.erase(which), 1u);
				}
			}

			/// Around all that's drawn
			Box Bounds() const
			{
				Box box;
				for (const auto& [id, mesh] : meshes)
				{
					for (const auto& vertex : mesh.part.vertices)
						box.Add(math::VectorTransform(mesh.corner + Vector3d{vertex.place.x, vertex.place.y, vertex.place.z}, places.at(mesh.place)));
				}
				return box;
			}
			std::size_t Marked(MarkLayer layer) const
			{
				std::size_t count = 0;
				for (const auto& [id, mark] : marks)
					count += mark.first == layer ? mark.second : 0;
				return count;
			}

			struct Mesh
			{
				int place = 0;
				Vector3d corner;
				SurfacePart part;
			};
			std::map<int, math::Matrix3x4d> places;
			std::map<int, Mesh> meshes;
			std::map<int, std::pair<MarkLayer, std::size_t>> marks;
			int last = 0;
			int made = 0;
		};
	}

	TEST(EditorLiveMeshes, FollowsEditsAndDrags)
	{
		Bench bench;
		FakeTarget target;
		{
			LiveMeshes live(bench.editor, target);
			live.Update(false);
			EXPECT_EQ(target.meshes.size(), 2u);
			EXPECT_EQ(target.Bounds().high.x, 4128.0);
			EXPECT_EQ(target.Marked(MarkLayer::Selected), 24u);

			bench.editor.commands.Run("object.move");
			bench.Mouse(Kind::Move, -64, 0);
			live.Update(false);
			EXPECT_EQ(target.Bounds().low.x, -96.0);
			const int made = target.made;
			// only its place on the way
			bench.Mouse(Kind::Move, -128, 0);
			live.Update(false);
			EXPECT_EQ(target.made, made);
			EXPECT_EQ(target.Bounds().low.x, -160.0);
			bench.Press("Esc");
			live.Update(false);
			EXPECT_EQ(target.Bounds().low.x, -32.0);

			bench.editor.ChangeObject("Hide", false, bench.b, [](Object& object) { object.hidden = true; });
			live.Update(false);
			EXPECT_EQ(target.Bounds().high.x, 32.0);
			EXPECT_FALSE(live.Has(bench.b));
			live.Update(true);
			EXPECT_EQ(target.Marked(MarkLayer::Wire), 24u);
			bench.editor.commands.Run("edit.undo");
			live.Update(true);
			EXPECT_EQ(target.meshes.size(), 2u);
		}
		EXPECT_TRUE(target.places.empty() && target.meshes.empty() && target.marks.empty());
	}

	TEST(EditorLiveMeshes, MarksWhatsEdited)
	{
		Bench bench;
		FakeTarget target;
		LiveMeshes live(bench.editor, target);
		bench.editor.SetMode(Mode::Edit);
		live.Update(false);
		EXPECT_EQ(target.Marked(MarkLayer::EditVertices), 8u);
		EXPECT_EQ(target.Marked(MarkLayer::EditEdges), 24u);
		EXPECT_EQ(target.Marked(MarkLayer::EditFaces), 0u);
		EXPECT_EQ(target.Marked(MarkLayer::Selected), 0u);
		bench.editor.commands.Run("mesh.select_all");
		live.Update(false);
		EXPECT_EQ(target.Marked(MarkLayer::EditFaces), 36u);
		bench.editor.commands.Run("object.move");
		bench.Press("X");
		bench.Press("8");
		live.Update(false);
		EXPECT_EQ(target.Bounds().low.x, -24.0);
		bench.Press("Esc");
		live.Update(false);
		EXPECT_EQ(target.Bounds().low.x, -32.0);
		bench.editor.SetMode(Mode::Object);
		live.Update(false);
		EXPECT_EQ(target.Marked(MarkLayer::EditVertices), 0u);
		EXPECT_EQ(target.Marked(MarkLayer::Selected), 24u);
	}
}
