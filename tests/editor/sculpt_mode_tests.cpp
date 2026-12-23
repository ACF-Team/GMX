#include "editor/subdivide.h"
#include "editor_qt/logic/live_meshes.h"
#include "editor_qt/logic/pages.h"
#include "editor_qt/logic/sample.h"
#include "editor_qt/logic/sculpt_mode.h"
#include "editor_qt/logic/view_picture.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>

namespace gmx::editor
{
	namespace
	{
		using math::Vector3d;
		using Kind = OperationInput::Kind;
		using Button = OperationInput::Button;

		/// A block of many squares in Sculpt Mode, seen from the front, a unit a pixel
		struct Bench
		{
			Editor editor;
			ViewState view;
			Id block;

			explicit Bench(const Placement& placement = {})
			{
				Object object;
				object.id = block = Id::New();
				object.placement = placement;
				object.shape = SubdivideAll(*SubdivideAll(*BoxMesh({-128, -128, -128}, {128, 128, 128}, {"dev/dev_measuregeneric01"}), 7), 3);
				editor.Map().Do("Add", [&](Document::Draft& draft) { draft.Put(object); });
				view.width = view.height = 1000;
				view.camera.LookFrom(Viewpoint::Front);
				view.camera.orthographic = true;
				view.camera.target = placement.origin;
				view.camera.distance = view.camera.distance / view.camera.UnitsPerPixel(1000);
				editor.view = &view;
				editor.pointer = {&view, 0.0, 0.0};
				editor.Select(block, false);
				editor.commands.Run("mode.sculpt");
			}

			MeshPtr Mesh() const { return std::get<MeshPtr>(editor.Map().Objects().Find(block)->shape); }
			void Mouse(Kind kind, double x, double y, Button button = Button::None)
			{
				OperationInput input;
				input.kind = kind;
				input.at = {&view, x, y};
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
			bool Start(double x, double y, bool ctrl = false, bool shift = false)
			{
				editor.pointer = {&view, x, y, ctrl, shift};
				for (const auto& handles : editor.handles)
				{
					if (auto operation = handles->Grab(editor, editor.pointer))
					{
						editor.Start(std::move(operation), true);
						editor.UpdateStage();
						return true;
					}
				}
				return false;
			}
			void Stroke(double x, double y, double toX, double toY, bool ctrl = false, bool shift = false)
			{
				ASSERT_TRUE(Start(x, y, ctrl, shift));
				for (int i = 1; i <= 8; ++i)
					Mouse(Kind::Move, x + (toX - x) * i / 8.0, y + (toY - y) * i / 8.0);
				Mouse(Kind::Release, toX, toY, Button::Left);
			}
			/// How far the front goes out, seen from outside
			double Out() const
			{
				double most = -1e9;
				const auto mesh = Mesh();
				for (std::uint32_t v = 0; v < mesh->VertexCount(); ++v)
					most = std::max(most, -mesh->positions[v].y - 128.0);
				return most;
			}
		};

		class Counting final : public MeshTarget
		{
		public:
			int MakePlace(const math::Matrix3x4d&) override { return ++next; }
			void SetPlace(int, const math::Matrix3x4d&) override {}
			void FreePlace(int) override {}
			int MakeMesh(int, const Vector3d&, const std::string&, const SurfacePart& part) override
			{
				++made;
				vertices += part.vertices.size();
				return ++next;
			}
			void FreeMesh(int mesh) override { freed += mesh != 0; }
			int MakeMarks(int, const Vector3d&, MarkKind kind, MarkLayer, std::span<const MeshMark>) override
			{
				++marks[static_cast<int>(kind)];
				return ++next;
			}
			void FreeMarks(int) override {}

			int next = 0, made = 0, freed = 0;
			std::size_t vertices = 0;
			int marks[3] = {};
		};
	}

	TEST(SculptMode, AStrokeIsOneUndo)
	{
		Bench bench;
		const auto before = bench.Mesh();
		bench.Stroke(-40, 0, 60, 10);
		EXPECT_FALSE(bench.editor.Running());
		EXPECT_GT(bench.Out(), 1.0);
		EXPECT_EQ(bench.editor.Map().NextUndo()->name, "Draw");
		const auto after = bench.Mesh();
		bench.editor.commands.Run("edit.undo");
		EXPECT_EQ(bench.Mesh(), before);
		EXPECT_EQ(bench.editor.mode, Mode::Sculpt);
		bench.editor.commands.Run("edit.redo");
		EXPECT_EQ(bench.Mesh(), after);
		// and on from there
		bench.editor.commands.Run("edit.undo");
		bench.Stroke(-40, 0, 60, 10);
		EXPECT_EQ(bench.Mesh()->positions, after->positions);
	}

	TEST(SculptMode, CancelPutsItBack)
	{
		Bench bench;
		const auto state = bench.editor.Map().State();
		const auto before = bench.Mesh();
		for (const bool key : {true, false})
		{
			ASSERT_TRUE(bench.Start(0, 0));
			bench.Mouse(Kind::Move, 50, 0);
			EXPECT_NE(bench.editor.EditedMesh(), before);
			key ? bench.Press("Esc") : bench.Mouse(Kind::Press, 50, 0, Button::Right);
			EXPECT_FALSE(bench.editor.Running());
			EXPECT_EQ(bench.editor.EditedMesh(), before);
			EXPECT_EQ(bench.editor.Map().State(), state);
		}
		// nothing's there
		bench.Stroke(400, 400, 450, 450);
		EXPECT_EQ(bench.editor.Map().State(), state);
	}

	TEST(SculptMode, CtrlTurnsItAroundAndShiftSmooths)
	{
		Bench bench;
		bench.Stroke(-40, 0, 60, 0, true);
		EXPECT_LT(bench.Out(), 0.01);
		bench.editor.commands.Run("edit.undo");
		bench.Stroke(-40, 0, 60, 0);
		const double out = bench.Out();
		for (int i = 0; i < 4; ++i)
			bench.Stroke(-60, 0, 80, 0, false, true);
		EXPECT_EQ(bench.editor.Map().NextUndo()->name, "Smooth");
		EXPECT_LT(bench.Out(), out);
		EXPECT_EQ(bench.editor.sculpt.kind, BrushKind::Draw);
	}

	TEST(SculptMode, TheSameHoweverOftenTheMouseTells)
	{
		std::vector<MeshPtr> made;
		for (const int moves : {1, 7, 200})
		{
			for (const auto kind : {BrushKind::Draw, BrushKind::ClayStrips})
			{
				Bench bench;
				bench.editor.commands.Run(InfoOf(kind).id);
				bench.Start(-60, 20);
				for (int i = 1; i <= moves; ++i)
					bench.Mouse(Kind::Move, -60 + 120.0 * i / moves, 20);
				bench.Mouse(Kind::Release, 60, 20, Button::Left);
				made.push_back(bench.Mesh());
			}
		}
		for (std::size_t i = 2; i < made.size(); ++i)
		{
			double most = 0.0;
			for (std::uint32_t v = 0; v < made[i]->VertexCount(); ++v)
				most = std::max(most, std::abs(made[i]->positions[v].y - made[i % 2]->positions[v].y));
			EXPECT_LT(most, 1e-3);
		}
	}

	TEST(SculptMode, GrabFollowsInTheWorld)
	{
		for (const auto& placement : {Placement{}, Placement{{1000000, -1000000, 1000000}, {0, 0, 0}, {1, 1, 1}}, Placement{{100, 50, 0}, {0, 90, 0}, {0.5, -2, 3}}})
		{
			Bench bench(placement);
			bench.editor.commands.Run("tool.brush_grab");
			bench.editor.sculpt.Now().strength = 1.0;
			const auto before = bench.Mesh();
			bench.Stroke(0, 0, 30, -20);
			double most = 0.0;
			const auto after = bench.Mesh();
			const Sculpted sculpted{nullptr, placement};
			for (std::uint32_t v = 0; v < after->VertexCount(); ++v)
			{
				const auto &a = before->positions[v], &b = after->positions[v];
				const auto by = sculpted.Out({b.x, b.y, b.z}) - sculpted.Out({a.x, a.y, a.z});
				most = std::max(most, Length(by));
				EXPECT_NEAR(by.y, 0.0, 1e-6);
			}
			EXPECT_NEAR(most, std::hypot(30.0, 20.0), 1.0);
		}
	}

	TEST(SculptMode, FSetsTheRadiusAndShiftFTheStrength)
	{
		Bench bench;
		auto& sculpt = bench.editor.sculpt;
		const auto state = bench.editor.Map().State();
		bench.editor.commands.Run("sculpt.radius");
		bench.Mouse(Kind::Move, 25, 0);
		EXPECT_NEAR(sculpt.Radius(), 75.0, 1e-6);
		bench.Press("Esc");
		EXPECT_EQ(sculpt.Radius(), 50.0);
		bench.editor.pointer = {&bench.view, 0, 0};
		bench.editor.commands.Run("sculpt.radius");
		bench.Mouse(Kind::Move, -20, 0);
		bench.Mouse(Kind::Press, -20, 0, Button::Left);
		EXPECT_NEAR(sculpt.Radius(), 30.0, 1e-6);
		bench.editor.commands.Run("sculpt.strength");
		bench.Press("0");
		bench.Press(".");
		bench.Press("8");
		bench.Press("Enter");
		EXPECT_NEAR(sculpt.Now().strength, 0.8, 1e-9);
		EXPECT_EQ(bench.editor.Map().State(), state);
		sculpt.inUnits = true;
		bench.editor.pointer = {&bench.view, 0, 0};
		bench.editor.commands.Run("sculpt.radius");
		bench.Mouse(Kind::Move, 10, 0);
		bench.Press("Enter");
		EXPECT_NEAR(sculpt.units, 74.0, 1e-6);
		EXPECT_NEAR(sculpt.pixels, 30.0, 1e-6);
		SculptSettings read;
		read.Read(sculpt.Text());
		EXPECT_EQ(read.Text(), sculpt.Text());
		read.Read("1 2 nonsense");
		EXPECT_EQ(read.Text(), sculpt.Text());
	}

	TEST(SculptMode, MaskCommands)
	{
		Bench bench;
		auto& editor = bench.editor;
		editor.commands.Run("tool.brush_mask");
		EXPECT_EQ(editor.sculpt.kind, BrushKind::Mask);
		bench.Stroke(-40, 0, 40, 0);
		ASSERT_TRUE(MaskOf(*bench.Mesh()));
		editor.commands.Run("tool.brush_mask");
		EXPECT_EQ(editor.sculpt.kind, BrushKind::Draw);
		const auto masked = bench.Mesh();
		editor.commands.Run("sculpt.mask_invert");
		EXPECT_EQ(editor.Map().NextUndo()->name, "Invert Mask");
		editor.commands.Run("sculpt.mask_clear");
		EXPECT_FALSE(MaskOf(*bench.Mesh()));
		editor.commands.Run("edit.undo");
		editor.commands.Run("edit.undo");
		EXPECT_EQ(bench.Mesh(), masked);
		EXPECT_EQ(editor.mode, Mode::Sculpt);
	}

	TEST(SculptMode, SubdivideButton)
	{
		Bench bench;
		const auto before = bench.Mesh();
		bench.editor.sculpt.cuts = 2;
		const auto panels = SidebarPanels(bench.editor, bench.view, 1);
		ASSERT_EQ(panels.size(), 4u);
		EXPECT_EQ(panels.back().name, "Subdivide");
		panels.back().rows.back().fields.front().set(true, false);
		EXPECT_EQ(bench.Mesh()->FaceCount(), before->FaceCount() * 9);
		bench.Stroke(-40, 0, 40, 0);
		EXPECT_GT(bench.Out(), 1.0);
		bench.editor.commands.Run("edit.undo");
		bench.editor.commands.Run("edit.undo");
		EXPECT_EQ(bench.Mesh(), before);
		bench.editor.sculpt.cuts = 10;
		for (int i = 0; i < 2; ++i)
			bench.editor.commands.Run("sculpt.subdivide");
		EXPECT_FALSE(bench.editor.commands.Run("sculpt.subdivide"));
	}

	TEST(SculptMode, OnlyWhatChangedIsSent)
	{
		Bench bench;
		Counting target;
		LiveMeshes live(bench.editor, target);
		live.Update(false);
		const int all = target.made;
		// squares share their corners where it's flat
		EXPECT_LT(target.vertices, bench.Mesh()->FaceCount() * 2u);
		EXPECT_EQ(target.marks[0], 0);
		target.made = 0;
		bench.Start(0, 0);
		live.Update(false);
		EXPECT_GT(target.made, 0);
		EXPECT_LE(target.made, all / 2);
		bench.Press("Esc");
		target.made = 0;
		live.Update(false);
		EXPECT_GT(target.made, 0);
		bench.editor.commands.Run("tool.brush_mask");
		target.made = 0;
		bench.Start(0, 0);
		live.Update(false);
		EXPECT_EQ(target.made, 0);
		EXPECT_GT(target.marks[0], 0);
		bench.editor.Cancel();
		target.marks[1] = 0;
		live.Update(true);
		EXPECT_GT(target.marks[1], 0);
	}

	TEST(SculptMode, CircleIsWhereTheMouseIs)
	{
		Bench bench;
		ViewShapes shapes;
		const auto draw = [&](double x, double y) {
			shapes = {};
			bench.editor.pointer = {&bench.view, x, y};
			for (const auto& handles : bench.editor.handles)
			{
				handles->Hover(bench.editor, bench.editor.pointer);
				handles->Draw(bench.editor, bench.view, {}, shapes);
			}
		};
		draw(20, -30);
		ASSERT_FALSE(shapes.flat.empty());
		for (const auto& point : shapes.flat.front().points)
			EXPECT_NEAR(std::hypot(point.x - 20, point.y + 30), 50.0, 1e-6);
		draw(300, 300);
		EXPECT_EQ(shapes.flat.size(), 2u);
		bench.editor.commands.Run("mode.object");
		draw(20, -30);
		EXPECT_TRUE(shapes.flat.empty());
	}

	TEST(SculptMode, LeavesWithTheObject)
	{
		Bench bench;
		bench.editor.Select({}, false);
		EXPECT_EQ(bench.editor.mode, Mode::Object);
		EXPECT_FALSE(bench.Start(0, 0));
		EXPECT_FALSE(bench.editor.commands.Run("mode.sculpt"));
		EXPECT_FALSE(bench.editor.commands.Run("sculpt.radius"));
	}

	// Run it with --gtest_also_run_disabled_tests
	TEST(SculptMode, DISABLED_Times)
	{
		const auto time = [](auto&& fn) {
			const auto start = std::chrono::steady_clock::now();
			fn();
			return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
		};
		Bench bench;
		auto& editor = bench.editor;
		editor.commands.Run("mode.object");
		editor.sculpt.cuts = 12;
		std::printf("cut %.1f ms\n", time([&] {
			editor.commands.Run("mode.sculpt");
			editor.commands.Run("sculpt.subdivide");
		}));
		std::printf("%u vertices\n", bench.Mesh()->VertexCount());
		Counting target;
		LiveMeshes live(editor, target);
		std::printf("shown at first %.1f ms\n", time([&] { live.Update(false); }));
		for (const double radius : {25.0, 50.0, 200.0})
		{
			for (const auto kind : {BrushKind::Draw, BrushKind::ClayStrips, BrushKind::Grab, BrushKind::Mask})
			{
				editor.sculpt.kind = kind;
				editor.sculpt.SetRadius(radius);
				std::vector<double> dabs, shows;
				target.made = 0;
				target.vertices = 0;
				const double first = time([&] { bench.Start(-60, 0); });
				for (int i = 0; i < 20; ++i)
				{
					OperationInput input;
					input.at = {&bench.view, -60.0 + i * 6.0, 0.0};
					dabs.push_back(time([&] {
						editor.Input(input);
						editor.UpdateStage();
					}));
					shows.push_back(time([&] { live.Update(false); }));
				}
				const double last = time([&] { bench.Mouse(Kind::Release, 60, 0, Button::Left); });
				const double after = time([&] { live.Update(false); });
				std::ranges::sort(dabs);
				std::ranges::sort(shows);
				std::printf("radius %3.0f %-11s first %5.2f, a move %5.2f most %5.2f, meshes %5.2f most %5.2f (%d of %zu vertices each), let go %5.2f and %5.2f ms\n", radius, InfoOf(kind).name, first,
					dabs[10], dabs.back(), shows[10], shows.back(), target.made / 20, target.vertices / std::max(1, target.made), last, after);
				std::printf("   undo %.2f ms, shown %.2f ms\n", time([&] { editor.commands.Run("edit.undo"); }), time([&] { live.Update(false); }));
			}
		}
	}
}
