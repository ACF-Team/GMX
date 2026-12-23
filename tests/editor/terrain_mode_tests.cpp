#include "editor/bounds.h"
#include "editor/height_picture.h"
#include "editor/terrain.h"
#include "editor_qt/logic/editor.h"
#include "editor_qt/logic/live_meshes.h"
#include "editor_qt/logic/pages.h"
#include "editor_qt/logic/terrain_mode.h"
#include "gmx/math/transform.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>

namespace gmx::editor
{
	namespace
	{
		using math::Vector3d;
		using Kind = OperationInput::Kind;
		using Button = OperationInput::Button;

		/// Only what's drawn of heightmaps
		class Ground final : public MeshTarget
		{
		public:
			struct Piece
			{
				double area = 0.0;
				std::size_t vertices = 0;
				std::vector<int> numbers;
				double high = -1.0e9;
			};

			int MakePlace(const math::Matrix3x4d&) override { return ++last; }
			void SetPlace(int, const math::Matrix3x4d&) override {}
			void FreePlace(int) override {}
			int MakeMesh(int, const Vector3d&, const std::string&, const SurfacePart&) override { return ++last; }
			void FreeMesh(int mesh) override
			{
				if (pieces.erase(mesh))
					++freed;
			}
			int MakeMarks(int, const Vector3d&, MarkKind, MarkLayer, std::span<const MeshMark>) override { return ++last; }
			void FreeMarks(int) override {}
			int MakeGround(int, const Vector3d& corner, const Vector3d&, const std::vector<std::string>& materials, const std::vector<int>& numbers, const SurfacePart& part) override
			{
				EXPECT_LE(part.vertices.size(), 65536u);
				EXPECT_LE(materials.size(), 4u);
				Piece piece{0.0, part.vertices.size(), numbers};
				for (std::size_t i = 0; i < part.indices.size(); i += 3)
				{
					const auto &a = part.vertices[part.indices[i]].place, &b = part.vertices[part.indices[i + 1]].place, &c = part.vertices[part.indices[i + 2]].place;
					// from above, so without what hangs down. Clockwise is up
					const double twice = (double(c.x) - a.x) * (double(b.y) - a.y) - (double(b.x) - a.x) * (double(c.y) - a.y);
					EXPECT_GE(twice, -1.0e-3);
					piece.area += twice * 0.5;
				}
				for (const auto& vertex : part.vertices)
					piece.high = std::max(piece.high, corner.z + vertex.place.z);
				++made;
				pieces[++last] = piece;
				return last;
			}
			std::vector<std::uint8_t> LevelGround(const GroundPlace&) override { return level; }
			std::vector<float> LevelHeights(const GroundPlace&, int) override { return std::vector<float>(129 * 129, 1000.0f); }
			void HideGround(const GroundPlace&, std::span<const std::uint8_t> chunks) override { shown.assign(chunks.begin(), chunks.end()); }

			double Area() const
			{
				double area = 0.0;
				for (const auto& [id, piece] : pieces)
					area += piece.area;
				return area;
			}

			std::map<int, Piece> pieces;
			std::vector<std::uint8_t> level, shown;
			int last = 0, made = 0, freed = 0;
		};

		struct Bench
		{
			Editor editor;
			ViewState view;
			Id id;

			explicit Bench(double size = 32768.0, double spacing = 32.0, const Placement& placement = {})
			{
				auto ground = MakeGround(size, size, spacing, std::vector<std::string>{"a", "b", "c", "d", "e", "f"});
				ground.placement = placement;
				id = ground.id;
				editor.Map().Do("Add", [&](Document::Draft& draft) { draft.Put(ground); });
				view.width = view.height = 1000;
				view.camera.LookFrom(Viewpoint::Top);
				view.camera.orthographic = true;
				view.camera.target = placement.origin;
				// 8 units a pixel
				view.camera.distance = view.camera.distance / view.camera.UnitsPerPixel(1000) * 8.0;
				editor.view = &view;
				editor.pointer = {&view, 0.0, 0.0};
				editor.Select(id, false);
			}

			const Heightmap& Now() const { return *std::get<HeightmapPtr>(editor.Map().Objects().Find(id)->shape); }
			double Over(double x, double y) const
			{
				const auto& object = *editor.Map().Objects().Find(id);
				return HeightsOf(object, std::get<HeightmapPtr>(object.shape))->Over(x, y);
			}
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
			/// As a view does it. False when there's no brush there
			bool Down(double x, double y, bool ctrl = false, bool shift = false)
			{
				const Pointer at{&view, x, y, ctrl, shift};
				editor.pointer = at;
				for (const auto& handles : editor.handles)
				{
					if (auto operation = handles->Grab(editor, at))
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
				ASSERT_TRUE(Down(x, y, ctrl, shift));
				Mouse(Kind::Move, (x + toX) * 0.5, (y + toY) * 0.5);
				Mouse(Kind::Move, toX, toY);
				Mouse(Kind::Release, toX, toY, Button::Left);
			}
		};

		Property& Setting(std::vector<PropertyRow>& rows, const std::string& label)
		{
			return std::ranges::find(rows, label, &PropertyRow::label)->fields.front();
		}

		void ExpectWhole(const Object& object)
		{
			auto whole = object;
			auto heightmap = *std::get<HeightmapPtr>(object.shape);
			heightmap.result.clear();
			whole.shape = std::make_shared<const Heightmap>(heightmap);
			PutTogether(whole);
			const auto &a = *std::get<HeightmapPtr>(object.shape), &b = *std::get<HeightmapPtr>(whole.shape);
			ASSERT_EQ(a.result.size(), b.result.size());
			for (const auto& tile : a.result)
				EXPECT_TRUE(std::ranges::any_of(b.result, [&](const HeightTilePtr& other) { return *other == *tile; }));
		}
	}

	TEST(EditorTerrainMode, SculptsAndUndoes)
	{
		Bench bench;
		EXPECT_FALSE(bench.Down(0, 0));
		ASSERT_TRUE(bench.editor.commands.Run("ground.sculpt_mode"));
		const auto before = bench.editor.Map().Objects().Find(bench.id);
		bench.Stroke(0, 0, 100, 0);
		const auto after = bench.editor.Map().Objects().Find(bench.id);
		EXPECT_EQ(StatusOf(bench.editor)[1], "Points 1025 x 1025");
		EXPECT_GT(bench.Over(0.0, 0.0), 10.0);
		EXPECT_GT(bench.Over(800.0, 0.0), 10.0);
		EXPECT_EQ(bench.Over(0.0, 2000.0), 0.0);
		ExpectWhole(*after);
		bench.editor.commands.Run("edit.undo");
		EXPECT_EQ(bench.editor.Map().Objects().Find(bench.id), before);
		EXPECT_EQ(bench.editor.mode, Mode::Sculpt);
		bench.editor.commands.Run("edit.redo");
		EXPECT_EQ(bench.editor.Map().Objects().Find(bench.id), after);
	}

	TEST(EditorTerrainMode, CancelsStrokes)
	{
		Bench bench;
		bench.editor.commands.Run("ground.sculpt_mode");
		const auto before = bench.editor.Map().Objects().Find(bench.id);
		for (const bool key : {true, false})
		{
			ASSERT_TRUE(bench.Down(0, 0));
			bench.Mouse(Kind::Move, 50, 0);
			EXPECT_NE(bench.editor.Shown(bench.id), before);
			key ? bench.Press("Esc") : bench.Mouse(Kind::Press, 50, 0, Button::Right);
			EXPECT_FALSE(bench.editor.Running());
			EXPECT_EQ(bench.editor.Shown(bench.id), before);
			EXPECT_FALSE(bench.editor.Map().NextUndo()->name == "Raise");
		}
	}

	TEST(EditorTerrainMode, EveryToolWorksAndCanBeSetAfter)
	{
		for (const char* tool : {"raise", "smooth", "flatten", "ramp", "erode", "paint", "holes"})
		{
			SCOPED_TRACE(tool);
			Bench bench;
			bench.editor.commands.Run("ground.sculpt_mode");
			// something to work on
			bench.Stroke(-20, 0, 40, 10);
			bench.Stroke(0, 30, 10, -30, true);
			ASSERT_TRUE(bench.editor.commands.Run(std::string("tool.ground_") + tool));
			EXPECT_TRUE(bench.editor.commands.IsOn(std::string("tool.ground_") + tool));
			bench.editor.ground.slot = 3;
			const auto before = bench.editor.Map().Objects().Find(bench.id);
			bench.Stroke(0, 0, 60, 20);
			const auto after = bench.editor.Map().Objects().Find(bench.id);
			EXPECT_NE(before, after);
			ExpectWhole(*after);
			ASSERT_TRUE(bench.editor.Last());
			auto rows = bench.editor.Last()->Settings(bench.editor, [&](bool again) { bench.editor.DoAgain(again); });
			Setting(rows, "Radius").set(1200.0, false);
			const auto wider = bench.editor.Map().Objects().Find(bench.id);
			EXPECT_NE(std::get<HeightmapPtr>(wider->shape)->layers[0].tiles, std::get<HeightmapPtr>(after->shape)->layers[0].tiles);
			ExpectWhole(*wider);
			rows = bench.editor.Last()->Settings(bench.editor, [&](bool again) { bench.editor.DoAgain(again); });
			Setting(rows, "Radius").set(512.0, false);
			// the same as the first time
			const auto &a = std::get<HeightmapPtr>(after->shape)->result, &b = bench.Now().result;
			ASSERT_EQ(a.size(), b.size());
			for (std::size_t i = 0; i < a.size(); ++i)
				EXPECT_TRUE(*a[i] == *b[i]);
			bench.editor.commands.Run("edit.undo");
			EXPECT_EQ(bench.editor.Map().Objects().Find(bench.id), before);
		}
	}

	TEST(EditorTerrainMode, FarAwayTurnedAndScaled)
	{
		Bench bench(16384.0, 32.0, {{1000000.0, -1000000.0, 3000.0}, {0.0, 35.0, 0.0}, {2.0, 2.0, 1.0}});
		bench.editor.commands.Run("ground.sculpt_mode");
		bench.Stroke(0, 0, 1, 0);
		EXPECT_GT(bench.Over(0.0, 0.0), 5.0);
		// 512 of the world's units are 256 of its own
		EXPECT_GT(bench.Over(200.0, 0.0), 0.0);
		EXPECT_EQ(bench.Over(300.0, 0.0), 0.0);
	}

	TEST(EditorTerrainMode, StrokesGoOnAPaintLayer)
	{
		Bench bench;
		bench.editor.commands.Run("ground.sculpt_mode");
		AddLayer(bench.editor, LayerKind::Noise);
		ASSERT_EQ(bench.Now().layers.size(), 2u);
		EXPECT_EQ(GroundLayer::Of(bench.Now().layers[0].settings).kind, LayerKind::Noise);
		// the noise is picked
		bench.Stroke(0, 0, 50, 0);
		EXPECT_TRUE(bench.Now().layers[0].tiles.empty());
		EXPECT_FALSE(bench.Now().layers[1].tiles.empty());
		RemoveLayer(bench.editor, 1);
		bench.Stroke(0, 0, 50, 0);
		ASSERT_EQ(bench.Now().layers.size(), 2u);
		EXPECT_EQ(GroundLayer::Of(bench.Now().layers[1].settings).kind, LayerKind::Paint);
	}

	TEST(EditorTerrainMode, ChangesLayers)
	{
		Bench bench;
		bench.editor.commands.Run("ground.sculpt_mode");
		bench.Stroke(0, 0, 50, 0);
		const double painted = bench.Over(0.0, 0.0);
		AddLayer(bench.editor, LayerKind::Noise);
		ChangeLayer(bench.editor, "Strength", false, 1, [](Settings& settings) { SetSetting(settings, "opacity", "0.5"); });
		ChangeLayer(bench.editor, "Show Layer", false, 0, [](Settings& settings) { SetSetting(settings, "shown", "0"); });
		EXPECT_NEAR(bench.Over(0.0, 0.0), painted * 0.5, 0.01);
		EXPECT_EQ(LayersOf(*bench.editor.Active())[1].shown, false);
		MoveLayer(bench.editor, 0, 1);
		EXPECT_EQ(LayersOf(*bench.editor.Active())[0].name, "Noise");
		ExpectWhole(*bench.editor.Active());
		for (int i = 0; i < 4; ++i)
			bench.editor.commands.Run("edit.undo");
		EXPECT_EQ(bench.Over(0.0, 0.0), painted);
		EXPECT_EQ(bench.Now().layers.size(), 1u);
	}

	TEST(EditorTerrainMode, LayersLeaveNothingOut)
	{
		// ground no layer has, and ground its layers don't give
		for (const bool some : {false, true})
		{
			Bench bench(8192.0);
			auto heightmap = bench.Now();
			heightmap.result = {std::make_shared<const HeightTile>(HeightTile::Of(0, 0, 0, std::vector<float>(256 * 256, 4.0f)))};
			if (!some)
				heightmap.layers.clear();
			bench.editor.ChangeObject("Test", false, bench.id, [&](Object& object) { object.shape = std::make_shared<const Heightmap>(heightmap); });
			AddLayer(bench.editor, LayerKind::Paint);
			EXPECT_EQ(bench.Over(-1000.0, -1000.0), 4.0);
			EXPECT_EQ(bench.Now().layers.size(), some ? 3u : 2u);
			// once is enough
			AddLayer(bench.editor, LayerKind::Paint);
			EXPECT_EQ(bench.Over(-1000.0, -1000.0), 4.0);
			EXPECT_EQ(bench.Now().layers.size(), some ? 4u : 3u);
			ResizeActiveGround(bench.editor, false, 12288.0, 8192.0, 32.0);
			EXPECT_NEAR(bench.Over(-1000.0, -1000.0), 4.0, 1.0e-3);
		}
	}

	TEST(EditorTerrainMode, BrokenOnesAreLeftAlone)
	{
		Bench bench(4096.0);
		for (const auto& grid : {hammermesh::HeightGrid{0, 0, 0, 0}, hammermesh::HeightGrid{17, 17, 0, 0}, hammermesh::HeightGrid{1, 300, 256, 0}})
		{
			Heightmap broken;
			broken.grid = grid;
			bench.editor.commands.Run("mode.object");
			bench.editor.ChangeObject("Test", false, bench.id, [&](Object& object) { object.shape = std::make_shared<const Heightmap>(broken); });
			Ground target;
			LiveMeshes live(bench.editor, target);
			live.Heights().See(bench.view, bench.view.camera);
			live.Update(true);
			EXPECT_FALSE(bench.editor.commands.Run("ground.sculpt_mode"));
			AddLayer(bench.editor, LayerKind::Noise);
			ResizeActiveGround(bench.editor, false, 512.0, 512.0, 32.0);
			EXPECT_TRUE(GroundPanels(bench.editor).empty());
			EXPECT_TRUE(target.pieces.empty());
		}
	}

	TEST(EditorTerrainMode, SetsTheBrushWithTheMouse)
	{
		Bench bench;
		bench.editor.commands.Run("ground.sculpt_mode");
		bench.editor.pointer = {&bench.view, 100.0, 0.0};
		ASSERT_TRUE(bench.editor.commands.Run("ground.radius"));
		// 64 pixels are 512 units
		bench.Mouse(Kind::Move, 100.0 + 64.0, 0.0);
		bench.Mouse(Kind::Press, 164.0, 0.0, Button::Left);
		EXPECT_NEAR(bench.editor.ground.radius, 1024.0, 1.0);
		ASSERT_TRUE(bench.editor.commands.Run("ground.strength"));
		bench.Press("0");
		bench.Press(".");
		bench.Press("2");
		bench.Press("Enter");
		EXPECT_NEAR(bench.editor.ground.strengths[0], 0.2, 1.0e-9);
		bench.editor.commands.Run("ground.radius");
		bench.Mouse(Kind::Move, 400.0, 0.0);
		bench.Press("Esc");
		EXPECT_NEAR(bench.editor.ground.radius, 1024.0, 1.0);
	}

	TEST(EditorTerrainMode, AddsOneAndResizesIt)
	{
		Editor editor;
		ASSERT_TRUE(editor.commands.Run("add.heightmap"));
		ASSERT_TRUE(editor.Active());
		const auto id = editor.Active()->id;
		auto rows = editor.Last()->Settings(editor, [&](bool again) { editor.DoAgain(again); });
		Setting(rows, "Size X").set(4096.0, false);
		EXPECT_EQ(editor.Active()->id, id);
		EXPECT_EQ(std::get<HeightmapPtr>(editor.Active()->shape)->grid.pointsX, 129u);
		ResizeActiveGround(editor, false, 8192.0, 4096.0, 32.0);
		EXPECT_EQ(std::get<HeightmapPtr>(editor.Active()->shape)->grid.pointsX, 257u);
		editor.commands.Run("edit.undo");
		editor.commands.Run("edit.undo");
		EXPECT_EQ(editor.Map().Objects().Size(), 0u);
	}

	TEST(EditorTerrainMode, ReadsPictures)
	{
		// 2 by 2, 16 bit grey: 0, 65535, 32768, 1, packed with nothing left out
		const std::uint8_t png[] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n', 0, 0, 0, 13, 'I', 'H', 'D', 'R', 0, 0, 0, 2, 0, 0, 0, 2, 16, 0, 0, 0, 0, 0, 0, 0, 0,
			0, 0, 0, 21, 'I', 'D', 'A', 'T', 0x78, 0x01, 0x01, 10, 0, 0xf5, 0xff, 0, 0, 0, 0xff, 0xff, 0, 0x80, 0, 0, 1, 0x0e, 0xfe, 0x02, 0x80, 0, 0, 0, 0,
			0, 0, 0, 0, 'I', 'E', 'N', 'D', 0, 0, 0, 0};
		const auto picture = ReadPng(png);
		ASSERT_TRUE(picture) << picture.error();
		EXPECT_EQ(picture->values, (std::vector<std::uint16_t>{0, 65535, 32768, 1}));
		EXPECT_FALSE(ReadPng(std::span(png).first(40)));
	}

	TEST(EditorLiveHeights, PiecesCoverItAll)
	{
		Bench bench(65536.0 - 160.0, 32.0);
		Ground target;
		LiveMeshes live(bench.editor, target);
		const double all = (65536.0 - 160.0) * (65536.0 - 160.0);
		// by the last point, a bit more than a picture's floats
		auto expectAll = [&] { EXPECT_NEAR(target.Area() / all, 1.0, 1.0e-6); };
		auto camera = bench.view.camera;
		camera.orthographic = false;
		bench.view.camera = camera;
		std::size_t most = 0;
		for (const auto& at : {Vector3d{0, 0, 300}, Vector3d{30000, 30000, 200}, Vector3d{-20000, 10000, 60000}, Vector3d{100, 100, 100}})
		{
			bench.view.camera.distance = 1000.0;
			bench.view.camera.target = at - Vector3d{0, 0, 1000.0};
			for (int i = 0; i < 40; ++i)
			{
				live.Heights().See(bench.view, bench.view.camera);
				live.Update(false);
				expectAll();
			}
			// nothing's made once it's fine enough
			const int made = target.made;
			live.Heights().See(bench.view, bench.view.camera);
			live.Update(false);
			EXPECT_EQ(target.made, made);
			most = std::max(most, target.pieces.size());
		}
		EXPECT_LT(most, 600u);
		EXPECT_GT(most, 60u);
	}

	TEST(EditorLiveHeights, OnlyWhatsTouchedIsMadeAgain)
	{
		Bench bench;
		Ground target;
		LiveMeshes live(bench.editor, target);
		auto update = [&] {
			live.Heights().See(bench.view, bench.view.camera);
			live.Update(false);
		};
		update();
		bench.editor.commands.Run("ground.sculpt_mode");
		update();
		const int before = target.made;
		const auto pieces = target.pieces.size();
		ASSERT_TRUE(bench.Down(0, 0));
		update();
		EXPECT_GT(target.made, before);
		EXPECT_LE(target.made, before + 9);
		EXPECT_EQ(target.pieces.size(), pieces);
		const int during = target.made;
		bench.Press("Esc");
		update();
		EXPECT_LE(target.made, during + 9);
		EXPECT_NEAR(target.Area(), 32768.0 * 32768.0, 1000.0);
		bench.editor.commands.Run("mode.object");
		bench.editor.commands.Run("object.hide");
		update();
		EXPECT_TRUE(target.pieces.empty());
		EXPECT_FALSE(live.Has(bench.id));
	}

	TEST(EditorLiveHeights, LeavesTheCompiledMapsChunksOut)
	{
		Bench bench;
		Ground target;
		LiveMeshes live(bench.editor, target);
		auto update = [&] {
			for (int i = 0; i < 20; ++i)
			{
				live.Heights().See(bench.view, bench.view.camera);
				live.Update(false);
			}
		};
		update();
		// two of 8 by 8 chunks, the middle one's under the brush
		target.level.assign(64, 0);
		target.level[4 * 8 + 4] = target.level[9] = 1;
		live.Heights().SetLevel(bench.editor.Map().Objects());
		update();
		EXPECT_NEAR(target.Area(), 4096.0 * 4096.0 * 62.0, 1000.0);
		EXPECT_EQ(target.shown, target.level);
		bench.editor.commands.Run("ground.sculpt_mode");
		bench.Stroke(100, -100, 120, -100);
		update();
		EXPECT_NEAR(target.Area(), 4096.0 * 4096.0 * 63.0, 1000.0);
		EXPECT_EQ(target.shown[4 * 8 + 4], 0);
		EXPECT_EQ(target.shown[9], 1);
		// still where a road had moved it
		EXPECT_TRUE(std::ranges::any_of(target.pieces, [](const auto& each) { return each.second.high > 1010.0; }));
		// back as the compiled map has it
		bench.editor.commands.Run("edit.undo");
		update();
		EXPECT_NEAR(target.Area(), 4096.0 * 4096.0 * 62.0, 1000.0);
		EXPECT_EQ(target.shown, target.level);
	}
}
