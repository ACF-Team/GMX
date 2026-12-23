// The editor at the sizes maps get to: a mesh of a million vertices and 500,000 entities. GMX_EDITOR_SPEED_SIDE is how many
// vertices a side the mesh has that every mesh command is run on

#include "random_steps.h"
#include "timing.h"
#include "ugly_map.h"

#include "editor/map_file.h"
#include "editor_qt/logic/live_meshes.h"
#include "editor_qt/logic/mesh_tool.h"
#include "editor_qt/logic/transform.h"
#include "editor_qt/logic/view_shapes.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <thread>

namespace gmx::editor
{
	namespace
	{
		using Kind = OperationInput::Kind;

		/// Takes everything and keeps none of it
		class NoTarget final : public MeshTarget
		{
		public:
			int MakePlace(const math::Matrix3x4d&) override { return ++last_; }
			void SetPlace(int, const math::Matrix3x4d&) override {}
			void FreePlace(int) override {}
			int MakeMesh(int, const math::Vector3d&, const std::string&, const SurfacePart&) override { return ++last_; }
			void FreeMesh(int) override {}
			int MakeMarks(int, const math::Vector3d&, MarkKind, MarkLayer, std::span<const MeshMark>) override { return ++last_; }
			void FreeMarks(int) override {}

		private:
			int last_ = 0;
		};

		/// Milliseconds, more for a machine with few cores
		double Most(double most) { return most * std::max(1.0, 16.0 / std::max(1u, std::thread::hardware_concurrency())); }

		struct Bench
		{
			explicit Bench(Table objects)
			{
				view.width = 1600;
				view.height = 900;
				editor.view = &view;
				editor.pointer = {&view, 0.0, 0.0};
				Time("opened", 1, [&](int) { editor.Open(LoadedMap::From(std::make_unique<Document>(std::move(objects)), "big")); }, Most(20000));
				live.emplace(editor, target);
				Time("drawn for the first time", 1, [&](int) { live->Update(false); }, Most(20000));
			}

			void Give(Kind kind, double x, double y, const char* key = nullptr)
			{
				OperationInput input;
				input.kind = kind;
				input.at = {&view, x, y};
				if (key)
					input.key = *Key::Parse(key);
				editor.Input(input);
			}
			/// As each time the views are drawn
			void Frame()
			{
				editor.UpdateStage();
				live->Update(false);
				BoxesIn(editor, view.camera, Shading::Solid, view.width, view.height, false, [&](const Object& object) { return live->Has(object.id); });
			}
			/// From its first frame to the last edit it leaves
			void Moves(const char* what, double frame, double end)
			{
				ASSERT_TRUE(editor.commands.Run("object.move")) << what;
				const std::string name = what;
				Frame();
				Time((name + ", a frame").c_str(), 9, [&](int i) {
					Give(Kind::Move, 10.0 * i + 10.0, 5.0);
					Frame();
				}, Most(frame));
				Time((name + ", done").c_str(), 1, [&](int) {
					Give(Kind::Key, 100.0, 5.0, "Enter");
					Frame();
				}, Most(end));
				Time((name + ", undone").c_str(), 1, [&](int) {
					editor.commands.Run("edit.undo");
					Frame();
				}, Most(end));
				EXPECT_FALSE(editor.Running());
			}

			Editor editor;
			ViewState view;
			NoTarget target;
			std::optional<LiveMeshes> live;
		};

		Table WithMesh(hammermesh::MeshData mesh)
		{
			Object object;
			object.id = Id::New();
			object.name = "ground";
			object.shape = std::make_shared<const hammermesh::MeshData>(std::move(mesh));
			Table table;
			table.Put(std::make_shared<const Object>(std::move(object)));
			return table;
		}

		/// Around the middle
		void SelectSome(Editor& editor, int side, int across)
		{
			auto parts = MeshParts::Of(*editor.EditedMesh(), PartKind::Vertices);
			for (int y = 0; y < across; ++y)
			{
				for (int x = 0; x < across; ++x)
					parts.vertices[static_cast<std::size_t>((side / 2 + y) * side + side / 2 + x)] = 1;
			}
			parts.Follow(*editor.EditedMesh());
			editor.SetParts(std::move(parts));
		}
	}

	TEST(EditorSpeed, AMillionVertices)
	{
		constexpr int side = 1000;
		Bench bench(WithMesh(Sheet(side - 1, 16.0)));
		auto& editor = bench.editor;
		editor.commands.Run("view.frame_all");
		editor.commands.Run("select.all");
		Time("into Edit Mode", 1, [&](int) {
			editor.commands.Run("mode.edit");
			bench.Frame();
		}, Most(20000));
		ASSERT_TRUE(editor.Parts());
		Time("a few vertices selected", 5, [&](int i) {
			SelectSome(editor, side, 10 + i);
			bench.Frame();
		}, Most(1500));
		bench.Moves("a few moved", 1000, 2000);
		Time("all selected", 3, [&](int i) {
			editor.commands.Run(i % 2 ? "mesh.select_none" : "mesh.select_all");
			bench.Frame();
		}, Most(5000));
		bench.Moves("all moved", 3000, 5000);
		std::optional<EditMesh> opened;
		Time("opened for a tool", 3, [&](int) { opened = OpenMesh(*editor.EditedMesh(), *editor.Parts()); }, Most(3000));
		Time("given back by it", 3, [&](int) { opened->To(nullptr, EditMesh::Corners::Kept); }, Most(3000));
		Time("back to Object Mode", 1, [&](int) {
			editor.commands.Run("mode.object");
			bench.Frame();
		}, Most(5000));
	}

	TEST(EditorSpeed, HalfAMillionEntities)
	{
		constexpr int side = 708;
		std::vector<Table::Bucket> buckets(Table::BucketCount);
		steps::Dice dice(1);
		const auto entity = std::make_shared<const Entity>(Entity{"prop_static", {{"model", "models/props_c17/oildrum001.mdl"}, {"solid", "6"}}, {}});
		Table table;
		std::vector<std::shared_ptr<const Object>> made;
		for (int i = 0; i < side * side; ++i)
		{
			Object object;
			object.id = Id::New();
			object.name = "prop " + std::to_string(i % 1000);
			object.placement.origin = {(i % side) * 64.0, (i / side) * 64.0, dice.Between(0, 64)};
			object.entity = entity;
			made.push_back(std::make_shared<const Object>(std::move(object)));
		}
		table.Change(made.size(), [&](std::size_t i) { return made[i]->id; }, [&](std::size_t i) -> const ObjectPtr& { return made[i]; });
		made.clear();
		Bench bench(std::move(table));
		auto& editor = bench.editor;
		bench.view.camera.target = {side * 32.0, side * 32.0, 0.0};
		std::size_t found = 0;
		Time("a click", 9, [&](int i) {
			editor.Click(bench.view, bench.view.camera, i * 7.0, 0.0, false);
			found += !editor.selection.Empty();
			bench.Frame();
		}, Most(1000));
		EXPECT_GT(found, 0u);
		editor.Select(editor.Places().In(Box{{0, 0, -100}, {32, 32, 100}}).front().object->id, false);
		bench.Moves("one moved", 1000, 1000);
		Time("a quarter of it in a box", 5, [&](int) { found += editor.Places().In(Box{{0, 0, -100}, {side * 32.0, side * 32.0, 100}}).size(); }, Most(1000));
		Time("all selected", 3, [&](int) {
			editor.commands.Run("select.all");
			bench.Frame();
		}, Most(3000));
		EXPECT_EQ(editor.SelectedObjects(), static_cast<std::size_t>(side * side));
		bench.Moves("all moved", 3000, 10000);
		Time("all hidden", 1, [&](int) {
			editor.commands.Run("object.hide");
			bench.Frame();
		}, Most(10000));
		Time("and back", 1, [&](int) {
			editor.commands.Run("edit.undo");
			bench.Frame();
		}, Most(10000));

		const auto folder = std::filesystem::temp_directory_path() / ("gmx_editor_speed_" + Id::New().Text());
		std::filesystem::create_directories(folder);
		{
			MapFile file(folder / "map.gmxmap");
			Time("saved", 1, [&](int) { EXPECT_TRUE(file.Save(editor.Map().Objects(), {})); }, Most(30000));
			editor.Select(editor.Places().In(Box{{0, 0, -100}, {32, 32, 100}}).front().object->id, false);
			editor.MoveSelected({0, 0, 8}, false);
			Time("saved after one moved", 1, [&](int) { EXPECT_TRUE(file.Save(editor.Map().Objects(), {})); }, Most(5000));
		}
		Time("read", 1, [&](int) { EXPECT_TRUE(LoadedMap::Read(folder / "map.gmxmap")); }, Most(30000));
		std::error_code ignored;
		std::filesystem::remove_all(folder, ignored);
	}

	/// With a few parts selected, a few frames with the mouse, then done
	TEST(EditorSpeed, EveryMeshCommand)
	{
		const int side = std::max(20, static_cast<int>(steps::NumberFrom("GMX_EDITOR_SPEED_SIDE", 200.0)));
		Bench bench(WithMesh(Sheet(side - 1, 16.0)));
		auto& editor = bench.editor;
		editor.commands.Run("view.frame_all");
		editor.commands.Run("select.all");
		editor.commands.Run("mode.edit");
		bench.Frame();
		std::vector<std::string> names;
		for (const auto& command : editor.commands.All())
		{
			if (command.run && (command.place == "Mesh" || command.id == "object.move" || command.id == "object.rotate" || command.id == "object.scale"))
				names.push_back(command.id);
		}
		const auto before = editor.Map().State();
		for (const auto& name : names)
		{
			if (editor.mode != Mode::Edit)
			{
				editor.commands.Run("select.all");
				editor.commands.Run("mode.edit");
			}
			SelectSome(editor, side, 6);
			editor.pointer = {&bench.view, 0.0, 0.0};
			bench.Frame();
			if (!editor.commands.CanRun(name))
				continue;
			Time((name + ", first").c_str(), 1, [&](int) {
				editor.commands.Run(name);
				bench.Frame();
			}, Most(3000));
			if (editor.Running())
			{
				Time((name + ", a frame").c_str(), 5, [&](int i) {
					bench.Give(Kind::Move, 8.0 * i + 8.0, 3.0);
					bench.Frame();
				}, Most(1000));
				Time((name + ", done").c_str(), 1, [&](int) {
					bench.Give(Kind::Key, 40.0, 3.0, "Enter");
					editor.Cancel();
					bench.Frame();
				}, Most(3000));
			}
			// from the same mesh each
			for (int most = 0; editor.Map().State() != before && most < 100 && editor.commands.Run("edit.undo"); ++most)
				;
		}
	}
}
