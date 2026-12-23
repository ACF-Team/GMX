#include "editor/bounds.h"
#include "editor/edit_mesh.h"
#include "editor/mesh_surface.h"
#include "editor_qt/logic/editor.h"
#include "editor_qt/logic/make_block.h"
#include "editor_qt/logic/make_clip.h"
#include "editor_qt/logic/make_entity.h"
#include "editor_qt/logic/make_measure.h"
#include "editor_qt/logic/make_meshes.h"
#include "editor_qt/logic/make_paint.h"
#include "editor_qt/logic/make_shapes.h"
#include "editor_qt/logic/make_view.h"
#include "gmx/math/transform.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <random>

namespace gmx::editor
{
	namespace
	{
		using hammermesh::MeshData;
		using math::Vector3d;
		using Kind = OperationInput::Kind;
		using Button = OperationInput::Button;

		constexpr const char* Material = "dev/dev_measuregeneric01";

		Vector3d At(const MeshData& mesh, std::uint32_t v) { return {mesh.positions[v].x, mesh.positions[v].y, mesh.positions[v].z}; }

		Box BoundsOf(const MeshData& mesh)
		{
			Box box;
			for (std::uint32_t v = 0; v < mesh.VertexCount(); ++v)
				box.Add(At(mesh, v));
			return box;
		}

		/// Above 0 for faces that look out
		double VolumeOf(const MeshData& mesh)
		{
			const auto from = mesh.VertexCount() ? At(mesh, 0) : Vector3d();
			double six = 0.0;
			std::vector<std::uint32_t> triangles;
			for (std::uint32_t f = 0; f < mesh.FaceCount(); ++f)
			{
				hammermesh::Triangulate(mesh, f, triangles);
				for (std::size_t i = 0; i + 2 < triangles.size(); i += 3)
				{
					const auto a = At(mesh, mesh.cornerVerts[triangles[i]]) - from, b = At(mesh, mesh.cornerVerts[triangles[i + 1]]) - from, c = At(mesh, mesh.cornerVerts[triangles[i + 2]]) - from;
					six += Dot(a, Cross(c, b));
				}
			}
			return six / 6.0;
		}

		/// The first thing that isn't right with a closed mesh
		std::string Wrong(const MeshData& mesh)
		{
			auto edit = EditMesh::From(mesh);
			if (const auto wrong = edit.Check(); !wrong.empty())
				return wrong;
			if (edit.LeftOut())
				return "faces left out";
			for (const auto e : edit.Edges())
			{
				if (!edit.IsContinuous(e))
					return "open edge";
			}
			for (const auto v : edit.Vertices())
			{
				if (edit.VertexEdge(v) == EditMesh::None)
					return "loose vertex";
			}
			for (const auto f : edit.Faces())
			{
				if (!(edit.FaceArea(f) > 0.0))
					return "flat face";
			}
			return {};
		}

		std::vector<ShapeSettings> Several(ShapeKind kind)
		{
			std::vector<ShapeSettings> all;
			for (const int axis : {0, 1, 2})
			{
				for (const bool back : {false, true})
				{
					auto settings = ShapeSettings::Of(kind);
					settings.axis = axis;
					settings.back = back;
					all.push_back(settings);
					for (const int sides : {3, 4, 5, 7, 32})
					{
						settings.sides = sides;
						all.push_back(settings);
					}
				}
			}
			if (kind == ShapeKind::Arch || kind == ShapeKind::Torus)
			{
				for (const double arc : {30.0, 90.0, 180.0, 270.0, 360.0})
				{
					for (const double start : {0.0, 45.0, 100.0, -90.0})
					{
						for (const double wall : {1.0, 32.0, 5000.0})
						{
							for (const double up : {0.0, 8.0, -8.0, 500.0})
							{
								auto settings = ShapeSettings::Of(kind);
								settings.arc = arc;
								settings.startAngle = start;
								settings.wallWidth = wall;
								settings.addHeight = up;
								settings.sides = 8;
								settings.axis = 2;
								all.push_back(settings);
							}
						}
					}
				}
			}
			return all;
		}

		std::array<double, 2> TexelAt(const MeshData& mesh, std::uint32_t face, const Vector3d& at)
		{
			double u = 0.0, v = 0.0;
			hammermesh::BrushTexel(mesh.Mapping(face), &at.x, u, v);
			return {u, v};
		}

		/// Texels are the same a whole texture away
		void ExpectSameTexel(const std::array<double, 2>& a, const std::array<double, 2>& b)
		{
			for (int i = 0; i < 2; ++i)
				EXPECT_NEAR(std::remainder(a[static_cast<std::size_t>(i)] - b[static_cast<std::size_t>(i)], 16384.0), 0.0, 0.05);
		}

		struct Bench
		{
			Editor editor;
			ViewState front, eye, top;

			Bench()
			{
				for (auto* view : {&front, &eye, &top})
					view->width = view->height = 1000;
				front.camera.LookFrom(Viewpoint::Front);
				top.camera.LookFrom(Viewpoint::Top);
				for (auto* view : {&front, &top})
				{
					view->camera.orthographic = true;
					view->camera.distance /= view->camera.UnitsPerPixel(1000);
				}
				eye.camera.target = {};
				eye.camera.distance = 1000.0;
				eye.camera.pitch = 40.0;
				eye.camera.yaw = 70.0;
				editor.view = &front;
				editor.pointer = {&front};
			}

			Id Add(ShapeKind kind, const Box& box, ShapeSettings settings = {}, const char* material = Material)
			{
				Object object;
				object.id = Id::New();
				object.placement.origin = box.Centre();
				object.shape = std::make_shared<const MeshData>(MakeShape(kind, box, settings, material, box.Centre()));
				const auto id = object.id;
				editor.Map().Do("Add", [&](Document::Draft& draft) { draft.Put(std::move(object)); });
				return id;
			}
			const Object& Of(Id id) const { return *editor.Map().Objects().Find(id); }
			const MeshData& MeshOf(Id id) const { return *std::get<MeshPtr>(Of(id).shape); }
			std::size_t Count() const { return editor.Map().Objects().Size(); }

			Pointer Over(ViewState& view, const Vector3d& at)
			{
				const auto seen = view.camera.See(at, view.height);
				return {&view, seen.x, seen.y};
			}
			void Use(ViewState& view) { editor.view = &view; }
			void Give(Kind kind, const Pointer& at, Button button = Button::None)
			{
				OperationInput input;
				input.kind = kind;
				input.at = at;
				input.button = button;
				editor.Input(input);
				editor.UpdateStage();
			}
			/// As a view does: a handle, else what the tool does
			void Drag(ViewState& view, const Pointer& from, const Pointer& to, Button end = Button::Left)
			{
				editor.view = &view;
				editor.pointer = from;
				OperationPtr operation;
				for (auto handles = editor.handles.rbegin(); handles != editor.handles.rend() && !operation; ++handles)
					operation = (*handles)->Grab(editor, from);
				if (const auto tool = editor.toolDrags.find(editor.tool); !operation && tool != editor.toolDrags.end())
					operation = tool->second(from);
				if (!operation)
					return;
				editor.Start(std::move(operation), true);
				Give(Kind::Move, to);
				Draw();
				Give(end == Button::Left ? Kind::Release : Kind::Press, to, end);
				Draw();
			}
			void Click(ViewState& view, const Pointer& at)
			{
				editor.view = &view;
				editor.toolClicks.at(editor.tool)(at);
			}
			void Draw()
			{
				for (auto* view : {&front, &eye, &top})
				{
					ViewShapes shapes;
					const MarkColors colors;
					if (editor.Running())
						editor.Running()->Draw(editor, *view, colors, shapes);
					else
					{
						for (const auto& handles : editor.handles)
							handles->Draw(editor, *view, colors, shapes);
					}
					for (const auto& line : shapes.flat)
					{
						for (const auto& point : line.points)
							EXPECT_LT(std::abs(point.x) + std::abs(point.y), 2000.0);
					}
				}
			}
			template <class Tool>
			Tool& ToolOf()
			{
				for (const auto& handles : editor.handles)
				{
					if (auto* tool = dynamic_cast<Tool*>(handles.get()))
						return *tool;
				}
				throw std::runtime_error("no tool");
			}
			void ExpectUndo(const std::function<void()>& what)
			{
				const auto before = editor.Map().State();
				const auto count = Count();
				what();
				ASSERT_NE(editor.Map().State(), before);
				const auto after = editor.Map().State();
				editor.commands.Run("edit.undo");
				EXPECT_EQ(editor.Map().State(), before);
				EXPECT_EQ(Count(), count);
				editor.commands.Run("edit.redo");
				EXPECT_EQ(editor.Map().State(), after);
			}
		};
	}

	TEST(EditorMake, ShapesAreClosedAndFillTheirBox)
	{
		const Box boxes[] = {{{0, 0, 0}, {64, 64, 64}}, {{-8, 16, 24}, {120, 48, 280}}, {{1000000, -1000000, 999936}, {1000128, -999936, 1000000}}, {{0.25, 0.5, 0.125}, {0.5, 1.0, 0.25}},
			{{-65536, -65536, 0}, {65536, 65536, 8}}};
		for (int i = 1; i < ShapeKinds; ++i)
		{
			const auto kind = static_cast<ShapeKind>(i);
			for (const auto& box : boxes)
			{
				for (const auto& settings : Several(kind))
				{
					const auto mesh = MakeShape(kind, box, settings, Material, box.Centre());
					const auto what = std::string(NameOf(kind)) + " sides " + std::to_string(settings.sides) + " axis " + std::to_string(settings.axis) + " arc " + std::to_string(settings.arc) + " start " +
						std::to_string(settings.startAngle) + " wall " + std::to_string(settings.wallWidth) + " up " + std::to_string(settings.addHeight) + " box " + std::to_string(box.Size().x);
					ASSERT_EQ(Wrong(mesh), "") << what;
					// its faces bend too much for that when it's steeper than it's big
					if (kind != ShapeKind::Torus || std::abs(settings.addHeight) < box.Size().x)
						ASSERT_GT(VolumeOf(mesh), 0.0) << what;
					auto bounds = BoundsOf(mesh);
					bounds.low += box.Centre();
					bounds.high += box.Centre();
					if (settings.addHeight != 0.0)
						continue;
					// a sphere with few sides comes near it
					const double off = kind == ShapeKind::Arch || kind == ShapeKind::Torus || kind == ShapeKind::Sphere ? 1.0e-6 * std::max(1.0, Length(box.Size())) : 0.0;
					for (std::size_t axis = 0; axis < 3; ++axis)
					{
						ASSERT_NEAR(bounds.low[axis], box.low[axis], off) << what;
						ASSERT_NEAR(bounds.high[axis], box.high[axis], off) << what;
					}
				}
			}
		}
	}

	TEST(EditorMake, PlaneAndSpikeFaceTheRightWay)
	{
		const Box flat{{0, 0, 32}, {64, 128, 32}};
		auto settings = ShapeSettings::Of(ShapeKind::Plane);
		EXPECT_GT(FaceNormal(MakeShape(ShapeKind::Plane, flat, settings, Material, {}), 0).z, 0.0);
		settings.back = true;
		EXPECT_LT(FaceNormal(MakeShape(ShapeKind::Plane, flat, settings, Material, {}), 0).z, 0.0);
	}

	TEST(EditorMake, CornersAreOnWholeUnits)
	{
		const Box box{{8, 16, 0}, {136, 144, 64}};
		for (const auto kind : {ShapeKind::Box, ShapeKind::Wedge, ShapeKind::Cylinder, ShapeKind::Arch, ShapeKind::Stairs})
		{
			const auto mesh = MakeShape(kind, box, ShapeSettings::Of(kind), Material, {});
			for (std::uint32_t v = 0; v < mesh.VertexCount(); ++v)
			{
				for (std::size_t axis = 0; axis < 3; ++axis)
					ASSERT_EQ(At(mesh, v)[axis], std::round(At(mesh, v)[axis])) << NameOf(kind);
			}
		}
	}

	TEST(EditorMake, TexturesAreAlignedToTheWorld)
	{
		const Box box{{1000, -2000, 40}, {1064, -1900, 168}};
		const auto mesh = MakeShape(ShapeKind::Box, box, {}, Material, box.Centre());
		for (std::uint32_t f = 0; f < mesh.FaceCount(); ++f)
		{
			const auto normal = FaceNormal(mesh, f);
			const auto own = At(mesh, mesh.cornerVerts[mesh.FaceStart(f)]), world = own + box.Centre();
			const auto main = MainAxis(normal);
			const std::array<double, 2> expected{(main == 0 ? world.y : world.x) / 0.25, -(main == 2 ? world.y : world.z) / 0.25};
			ExpectSameTexel(TexelAt(mesh, f, own), expected);
			EXPECT_EQ(mesh.Mapping(f).scale[0], 0.25f);
		}
	}

	TEST(EditorMake, TransformKeepsTextures)
	{
		const Box box{{0, 0, 0}, {64, 96, 128}};
		std::mt19937 random(5);
		std::uniform_real_distribution<double> part(-1.0, 1.0);
		for (int i = 0; i < 200; ++i)
		{
			const auto before = MakeShape(ShapeKind::Cylinder, box, ShapeSettings::Of(ShapeKind::Cylinder), Material, box.Centre());
			Placement placement{{part(random) * 5000.0, part(random) * 5000.0, part(random) * 5000.0}, {part(random) * 180.0, part(random) * 180.0, part(random) * 180.0},
				{0.5 + std::abs(part(random)), 0.5 + std::abs(part(random)), (i % 2 ? -1.0 : 1.0) * (0.5 + std::abs(part(random)))}};
			auto after = before;
			Transform(after, MatrixOf(placement));
			ASSERT_EQ(Wrong(after), "");
			ASSERT_GT(VolumeOf(after), 0.0);
			for (std::uint32_t f = 0; f < before.FaceCount(); ++f)
			{
				const auto v = before.cornerVerts[before.FaceStart(f)];
				ExpectSameTexel(TexelAt(before, f, At(before, v)), TexelAt(after, f, At(after, v)));
			}
		}
	}

	TEST(EditorMake, ClipKeepsEverythingClosed)
	{
		std::mt19937 random(11);
		std::uniform_real_distribution<double> part(-1.0, 1.0);
		for (int i = 1; i < ShapeKinds; ++i)
		{
			const auto kind = static_cast<ShapeKind>(i);
			for (const auto& far : {Vector3d{}, Vector3d{1000000, -1000000, 1000000}})
			{
				const Box box{far, far + Vector3d{128, 192, 64}};
				auto settings = ShapeSettings::Of(kind);
				if (kind == ShapeKind::Torus)
					settings.wallWidth = 24.0;
				Placement placement{box.Centre(), {}, {1, 1, 1}};
				const auto mesh = MakeShape(kind, box, settings, Material, box.Centre());
				const double whole = VolumeOf(mesh);
				for (int cut = 0; cut < 120; ++cut)
				{
					Plane plane;
					if (cut < 40)
					{
						// on the grid, through corners often
						plane.normal[static_cast<std::size_t>(cut % 3)] = cut % 2 ? -1.0 : 1.0;
						plane.distance = Dot(plane.normal, far + Vector3d{1, 1, 1} * (8.0 * (cut / 2)));
					}
					else
					{
						plane.normal = Normalized(Vector3d{part(random), part(random), part(random)});
						plane.distance = Dot(plane.normal, box.Centre() + Vector3d{part(random) * 50.0, part(random) * 80.0, part(random) * 25.0});
					}
					double volumes = 0.0;
					for (const auto keep : {ClipSide::Front, ClipSide::Back})
					{
						auto half = EditMesh::From(mesh);
						Clip(half, placement, plane, keep, true);
						const auto data = half.To();
						const auto what = std::string(NameOf(kind)) + " cut " + std::to_string(cut) + " far " + std::to_string(far.x) + " side " + std::to_string(static_cast<int>(keep));
						ASSERT_EQ(Wrong(data), "") << what;
						const double volume = VolumeOf(data);
						ASSERT_GE(volume, 0.0) << what;
						volumes += volume;
						for (std::uint32_t v = 0; v < data.VertexCount(); ++v)
							ASSERT_GE((plane.Above(At(data, v) + box.Centre())) * (keep == ClipSide::Front ? 1.0 : -1.0), -1.0e-3) << what;
					}
					// a torus that isn't round has bent faces
					ASSERT_NEAR(volumes, whole, whole * (kind == ShapeKind::Torus ? 1.0e-3 : 1.0e-5)) << NameOf(kind) << " cut " << cut;
				}
			}
		}
	}

	TEST(EditorMake, ClipLeavesOpenMeshesOpen)
	{
		auto mesh = EditMesh::From(MakeShape(ShapeKind::Cylinder, {{0, 0, 0}, {64, 64, 64}}, ShapeSettings::Of(ShapeKind::Cylinder), Material, {}));
		std::uint32_t top = EditMesh::None;
		for (const auto f : mesh.Faces())
			top = mesh.FaceNormal(f).z > 0.5 ? f : top;
		mesh.RemoveFace(top);
		// half a face fan at one edge
		const auto e = mesh.LoopEdge(mesh.FaceLoop(0));
		const auto far = mesh.AddVertex({200, 200, 200});
		const std::uint32_t corners[] = {mesh.EdgeVertex(e, 0), mesh.EdgeVertex(e, 1), far};
		mesh.AddFace(corners);
		ASSERT_EQ(mesh.Check(), "");
		for (const double at : {32.0, 0.0, 64.0, 100.0})
		{
			for (const auto keep : {ClipSide::Front, ClipSide::Back, ClipSide::Both})
			{
				for (std::size_t axis = 0; axis < 3; ++axis)
				{
					auto cut = mesh;
					Plane plane{{}, at};
					plane.normal[axis] = 1.0;
					Clip(cut, {}, plane, keep, true);
					ASSERT_EQ(cut.Check(), "") << at << " " << axis;
				}
			}
		}
	}

	TEST(EditorMake, BlockToolDrawsSizesAndMakes)
	{
		Bench bench;
		auto& editor = bench.editor;
		ASSERT_TRUE(editor.commands.Run("tool.block"));
		auto& tool = bench.ToolOf<BlockTool>();
		EXPECT_FALSE(editor.commands.CanRun("tool.confirm"));
		bench.Drag(bench.front, bench.Over(bench.front, {-61, 0, 3}), bench.Over(bench.front, {66, 0, 97}));
		ASSERT_TRUE(tool.Has());
		// as deep as the first box is
		EXPECT_EQ(*tool.Drawn(), (Box{{-64, 0, 0}, {64, 64, 96}}));
		// inside moves it
		bench.Drag(bench.front, bench.Over(bench.front, {0, 0, 50}), bench.Over(bench.front, {17, 0, 58}));
		EXPECT_EQ(*tool.Drawn(), (Box{{-48, 0, 8}, {80, 64, 104}}));
		// the handle over its top, seen from above it's the far side
		auto handle = bench.Over(bench.front, {16, 0, 104});
		handle.y -= 9.0;
		auto to = handle;
		to.y -= 24.0;
		bench.Drag(bench.front, handle, to);
		EXPECT_EQ(*tool.Drawn(), (Box{{-48, 0, 8}, {80, 64, 128}}));
		handle = bench.Over(bench.top, {80, 64, 0});
		handle.x += 9.0;
		handle.y -= 9.0;
		to = handle;
		to.x -= 16.0;
		to.y -= 64.0;
		bench.Drag(bench.top, handle, to);
		EXPECT_EQ(*tool.Drawn(), (Box{{-48, 0, 8}, {64, 128, 128}}));
		// cancelling puts it back
		bench.Drag(bench.top, handle, to, Button::Right);
		EXPECT_EQ(*tool.Drawn(), (Box{{-48, 0, 8}, {64, 128, 128}}));
		EXPECT_EQ(bench.Count(), 0u);
		bench.ExpectUndo([&] { ASSERT_TRUE(editor.commands.Run("tool.confirm")); });
		EXPECT_FALSE(tool.Has());
		ASSERT_EQ(bench.Count(), 1u);
		editor.commands.Run("edit.undo");
		editor.commands.Run("edit.redo");
		editor.Map().Objects().ForEach([&](const ObjectPtr& object) { EXPECT_EQ(BoundsOf(*object), (Box{{-48, 0, 8}, {64, 128, 128}})); });
		// a second one is as deep as the first
		bench.Drag(bench.front, bench.Over(bench.front, {200, 0, 0}), bench.Over(bench.front, {264, 0, 64}));
		EXPECT_EQ(*tool.Drawn(), (Box{{200, 0, 0}, {264, 128, 64}}));
		ASSERT_TRUE(editor.commands.Run("tool.cancel"));
		EXPECT_FALSE(tool.Has());
		EXPECT_EQ(bench.Count(), 1u);
	}

	TEST(EditorMake, BlockToolStandsOnWhatsThere)
	{
		Bench bench;
		bench.Add(ShapeKind::Box, {{-256, -256, -16}, {256, 256, 7}});
		bench.editor.commands.Run("tool.block");
		auto& tool = bench.ToolOf<BlockTool>();
		bench.Drag(bench.eye, bench.Over(bench.eye, {-30, 0, 7}), bench.Over(bench.eye, {34, 95, 7}));
		ASSERT_TRUE(tool.Has());
		EXPECT_EQ(*tool.Drawn(), (Box{{-32, 0, 7}, {32, 96, 71}}));
		// its top pulled up
		bench.Drag(bench.eye, bench.Over(bench.eye, {0, 48, 71}), bench.Over(bench.eye, {0, 48, 130}));
		EXPECT_NEAR(tool.Drawn()->high.z, 128.0, 8.0);
		EXPECT_EQ(tool.Drawn()->low.z, 7.0);
	}

	TEST(EditorMake, ShapesGoInTheMeshInEditMode)
	{
		Bench bench;
		const auto id = bench.Add(ShapeKind::Box, {{0, 0, 0}, {64, 64, 64}});
		bench.editor.ChangeObject("Turn", false, id, [](Object& object) { object.placement.angles.y = 90.0; object.placement.scale = {2, 1, 1}; });
		bench.editor.Select(id, false);
		bench.editor.SetMode(Mode::Edit);
		bench.editor.view = &bench.front;
		bench.ExpectUndo([&] { ASSERT_TRUE(bench.editor.commands.Run("add.cylinder")); });
		EXPECT_EQ(bench.Count(), 1u);
		const auto& mesh = bench.MeshOf(id);
		EXPECT_EQ(mesh.VertexCount(), 8u + 16u);
		EXPECT_EQ(Wrong(mesh), "");
		EXPECT_EQ(bench.editor.Parts()->Vertices().size(), 16u);
		Box added;
		for (std::uint32_t v = 8; v < mesh.VertexCount(); ++v)
			added.Add(math::VectorTransform(At(mesh, v), MatrixOf(bench.Of(id).placement)));
		EXPECT_NEAR(added.Size().x, 64.0, 1.0e-6);
		EXPECT_NEAR(added.Size().y, 64.0, 1.0e-6);
		// its settings are changed after
		bench.editor.commands.Run("edit.undo");
		bench.editor.commands.Run("add.cylinder");
		auto rows = bench.editor.Last()->Settings(bench.editor, [&](bool again) { bench.editor.DoAgain(again); });
		rows.front().fields.front().set(12.0, false);
		EXPECT_EQ(bench.MeshOf(id).VertexCount(), 8u + 24u);
	}

	TEST(EditorMake, ClipToolCutsWhatsSelected)
	{
		Bench bench;
		auto& editor = bench.editor;
		const auto a = bench.Add(ShapeKind::Box, {{0, 0, 0}, {64, 64, 64}}), b = bench.Add(ShapeKind::Box, {{100, 0, 0}, {164, 64, 64}}), c = bench.Add(ShapeKind::Box, {{0, 0, 100}, {64, 64, 164}});
		for (const auto id : {a, b, c})
			editor.Select(id, true);
		editor.commands.Run("tool.clip");
		auto& tool = bench.ToolOf<ClipTool>();
		EXPECT_EQ(tool.Keep(), ClipSide::Front);
		// left to right, the front is under it
		bench.Drag(bench.front, bench.Over(bench.front, {-20, 0, 33}), bench.Over(bench.front, {200, 0, 31}));
		ASSERT_TRUE(tool.Has());
		bench.ExpectUndo([&] { ASSERT_TRUE(editor.commands.Run("tool.confirm")); });
		const bool under = editor.Map().Objects().Find(c) == nullptr;
		ASSERT_NE(editor.Map().Objects().Find(a), nullptr);
		EXPECT_EQ(BoundsOf(bench.Of(a)), under ? (Box{{0, 0, 0}, {64, 64, 32}}) : (Box{{0, 0, 32}, {64, 64, 64}}));
		EXPECT_EQ(Wrong(bench.MeshOf(a)), "");
		editor.commands.Run("edit.undo");
		editor.commands.Run("tool.clip");
		editor.commands.Run("tool.clip");
		EXPECT_EQ(tool.Keep(), ClipSide::Both);
		bench.Drag(bench.front, bench.Over(bench.front, {-20, 0, 32}), bench.Over(bench.front, {200, 0, 32}));
		editor.commands.Run("tool.confirm");
		EXPECT_EQ(bench.Count(), 5u);
		EXPECT_EQ(editor.selection.Size(), 5u);
		// nothing selected does nothing
		editor.Select({}, false);
		const auto state = editor.Map().State();
		bench.Drag(bench.front, bench.Over(bench.front, {-20, 0, 16}), bench.Over(bench.front, {200, 0, 16}));
		editor.commands.Run("tool.confirm");
		EXPECT_EQ(editor.Map().State(), state);
	}

	TEST(EditorMake, ClipInEditModeCutsSelectedFaces)
	{
		Bench bench;
		const auto id = bench.Add(ShapeKind::Box, {{0, 0, 0}, {64, 64, 64}});
		bench.editor.Select(id, false);
		bench.editor.SetMode(Mode::Edit);
		bench.editor.selectMode = 2;
		bench.editor.SetSelectMode(PartKind::Faces);
		auto parts = *bench.editor.Parts();
		parts.SetAll(bench.MeshOf(id), true);
		bench.editor.SetParts(parts);
		bench.editor.Start(std::make_unique<ClipOperation>(Plane{{0, 0, 1}, 32.0}, ClipSide::Both));
		EXPECT_EQ(bench.MeshOf(id).FaceCount(), 10u);
		EXPECT_EQ(Wrong(bench.MeshOf(id)), "");
		bench.editor.commands.Run("edit.undo");
		parts.SetAll(bench.MeshOf(id), false);
		bench.editor.SetParts(parts);
		const auto state = bench.editor.Map().State();
		bench.editor.Start(std::make_unique<ClipOperation>(Plane{{0, 0, 1}, 32.0}, ClipSide::Both));
		EXPECT_EQ(bench.editor.Map().State(), state);
	}

	TEST(EditorMake, EntitiesStandOnSurfaces)
	{
		Bench bench;
		auto& editor = bench.editor;
		editor.entities.Add({"light", {{"_light", "Brightness", Property::Kind::Text, "255 255 255 200", {}, {}}, {"style", "Appearance", Property::Kind::Number, "", {}, {}}},
			{{1, "Initially dark", true}, {2, "Other", false}}, {}, {}});
		bench.Add(ShapeKind::Box, {{-256, -256, -16}, {256, 256, 0}});
		editor.commands.Run("tool.entity");
		editor.Pick(2, "light");
		bench.ExpectUndo([&] { bench.Click(bench.eye, bench.Over(bench.eye, {33, 63, 0})); });
		const auto id = editor.selection.Active();
		const auto& light = bench.Of(id);
		EXPECT_EQ(light.placement.origin, (Vector3d{32, 64, 8}));
		EXPECT_EQ(light.placement.angles, Vector3d{});
		EXPECT_EQ(light.entity->classname, "light");
		EXPECT_EQ(light.entity->settings, (Settings{{"_light", "255 255 255 200"}, {"spawnflags", "1"}}));
		// from a side it's a mark first, which each view moves its own way
		const auto count = bench.Count();
		bench.Click(bench.front, bench.Over(bench.front, {40, 0, 72}));
		bench.Click(bench.top, bench.Over(bench.top, {48, 80, 0}));
		EXPECT_EQ(bench.Count(), count);
		ASSERT_TRUE(editor.commands.Run("tool.confirm"));
		EXPECT_EQ(bench.Of(editor.selection.Active()).placement.origin, (Vector3d{48, 80, 72}));
		bench.Click(bench.front, bench.Over(bench.front, {40, 0, 72}));
		ASSERT_TRUE(editor.commands.Run("tool.cancel"));
		EXPECT_EQ(bench.Count(), count + 1);
	}

	TEST(EditorMake, PaintsWhatTheMouseGoesOver)
	{
		Bench bench;
		auto& editor = bench.editor;
		const auto a = bench.Add(ShapeKind::Box, {{-64, 0, 0}, {0, 64, 64}}), b = bench.Add(ShapeKind::Box, {{0, 0, 0}, {64, 64, 64}});
		editor.commands.Run("tool.material");
		editor.Pick(0, "brick/brickwall017a");
		const auto painted = [&](Id id) {
			const auto& mesh = bench.MeshOf(id);
			int count = 0;
			for (std::uint32_t f = 0; f < mesh.FaceCount(); ++f)
				count += mesh.materials[mesh.Material(f)] == "brick/brickwall017a";
			return count;
		};
		bench.ExpectUndo([&] { bench.Drag(bench.front, bench.Over(bench.front, {-32, 0, 32}), bench.Over(bench.front, {32, 0, 32})); });
		EXPECT_EQ(painted(a), 1);
		EXPECT_EQ(painted(b), 1);
		auto shift = bench.Over(bench.front, {-32, 0, 32});
		shift.shift = true;
		bench.Click(bench.front, shift);
		EXPECT_EQ(painted(a), 6);
		// the right button and Alt pick up
		editor.Pick(0, {});
		EXPECT_TRUE(std::ranges::any_of(editor.rightClicks, [&](const auto& click) { return click(shift); }));
		EXPECT_EQ(editor.picked[0], "brick/brickwall017a");
		// cancelled, nothing is
		editor.Pick(0, "metal/metalroof005a");
		const auto state = editor.Map().State();
		bench.Drag(bench.front, bench.Over(bench.front, {-32, 0, 32}), bench.Over(bench.front, {32, 0, 32}), Button::Right);
		EXPECT_EQ(editor.Map().State(), state);
		// Assign in Edit Mode
		editor.Select(b, false);
		editor.SetMode(Mode::Edit);
		EXPECT_FALSE(editor.commands.CanRun("material.assign"));
		auto parts = *editor.Parts();
		parts.SetAll(bench.MeshOf(b), true);
		editor.SetParts(parts);
		ASSERT_TRUE(editor.commands.Run("material.assign"));
		const auto& mesh = bench.MeshOf(b);
		for (std::uint32_t f = 0; f < mesh.FaceCount(); ++f)
			EXPECT_EQ(mesh.materials[mesh.Material(f)], "metal/metalroof005a");
	}

	TEST(EditorMake, JoinAndApplyKeepPlacesAndTextures)
	{
		Bench bench;
		auto& editor = bench.editor;
		const auto a = bench.Add(ShapeKind::Box, {{0, 0, 0}, {64, 64, 64}}), b = bench.Add(ShapeKind::Cylinder, {{100, 0, 0}, {164, 64, 64}}, {}, "brick/brickwall017a");
		editor.ChangeObject("Turn", false, a, [](Object& object) { object.placement.angles = {0, 90, 0}; object.placement.scale = {1, 2, 1}; });
		editor.ChangeObject("Turn", false, b, [](Object& object) { object.placement.angles = {30, 20, 10}; object.placement.scale = {-1, 2, 1}; });
		const auto places = [&](Id id) {
			std::vector<Vector3d> all;
			for (std::uint32_t v = 0; v < bench.MeshOf(id).VertexCount(); ++v)
				all.push_back(math::VectorTransform(At(bench.MeshOf(id), v), MatrixOf(bench.Of(id).placement)));
			return all;
		};
		auto before = places(a);
		const auto theirs = places(b);
		before.insert(before.end(), theirs.begin(), theirs.end());
		editor.Select(b, true);
		editor.Select(a, true);
		ASSERT_EQ(editor.selection.Active(), a);
		bench.ExpectUndo([&] { ASSERT_TRUE(editor.commands.Run("object.join")); });
		EXPECT_EQ(bench.Count(), 1u);
		EXPECT_EQ(bench.MeshOf(a).materials.size(), 2u);
		EXPECT_EQ(Wrong(bench.MeshOf(a)), "");
		const auto same = [&] {
			const auto after = places(a);
			ASSERT_EQ(after.size(), before.size());
			for (std::size_t i = 0; i < after.size(); ++i)
				EXPECT_LT(Length(after[i] - before[i]), 1.0e-8);
		};
		same();
		for (const char* command : {"apply.rotation", "apply.scale", "apply.location"})
		{
			bench.ExpectUndo([&] { ASSERT_TRUE(editor.commands.Run(command)); });
			same();
			EXPECT_GT(VolumeOf(bench.MeshOf(a)), 0.0);
		}
		EXPECT_EQ(bench.Of(a).placement, Placement{});
	}

	TEST(EditorMake, TieAndMoveToWorld)
	{
		Bench bench;
		auto& editor = bench.editor;
		const auto a = bench.Add(ShapeKind::Box, {{0, 0, 0}, {64, 64, 64}}), b = bench.Add(ShapeKind::Box, {{100, 0, 0}, {164, 64, 64}});
		editor.Select(a, true);
		editor.Select(b, true);
		bench.ExpectUndo([&] { ASSERT_TRUE(editor.commands.Run("entity.tie")); });
		ASSERT_EQ(bench.Count(), 1u);
		editor.commands.Run("edit.undo");
		ASSERT_EQ(bench.Count(), 2u);
		ASSERT_TRUE(editor.commands.Run("entity.tie"));
		auto rows = editor.Last()->Settings(editor, [&](bool again) { editor.DoAgain(again); });
		ASSERT_EQ(rows.size(), 2u);
		rows[1].fields.front().set(false, false);
		EXPECT_EQ(bench.Count(), 2u);
		EXPECT_EQ(bench.Of(a).entity->classname, "func_detail");
		editor.Select(a, false);
		ASSERT_TRUE(editor.commands.Run("entity.to_world"));
		EXPECT_EQ(bench.Of(a).entity, nullptr);
		EXPECT_FALSE(editor.commands.CanRun("entity.to_world"));
		editor.Select({}, false);
		EXPECT_FALSE(editor.commands.CanRun("entity.tie"));
	}

	TEST(EditorMake, MeasuresOnTheGrid)
	{
		Bench bench;
		bench.editor.commands.Run("tool.measure");
		auto& tool = bench.ToolOf<MeasureTool>();
		bench.Drag(bench.front, bench.Over(bench.front, {1, 0, 2}), bench.Over(bench.front, {31, 0, 42}));
		ASSERT_TRUE(tool.Measured());
		EXPECT_NEAR(Length(tool.Measured()->to - tool.Measured()->from), std::hypot(32.0, 40.0), 1.0e-9);
		EXPECT_TRUE(bench.editor.commands.Run("tool.cancel"));
		EXPECT_FALSE(tool.Measured());
	}

	TEST(EditorMake, AddGoesToTheCursorInView)
	{
		Editor editor;
		ViewState view;
		view.width = view.height = 1000;
		editor.view = &view;
		const auto middle = SpotToAdd(editor).point;
		editor.cursor = view.camera.target + Vector3d{16.0, 8.0, 0.0};
		EXPECT_EQ(SpotToAdd(editor).point, editor.cursor);
		// behind the eye, and far to the side
		editor.cursor = view.camera.Position() - view.camera.Forward() * 100.0;
		EXPECT_EQ(SpotToAdd(editor).point, middle);
		editor.cursor = view.camera.target + view.camera.Right() * 100000.0;
		EXPECT_EQ(SpotToAdd(editor).point, middle);
	}

	TEST(EditorMake, EntitiesStayInsideTheMap)
	{
		Editor editor;
		ViewState view;
		view.width = view.height = 1000;
		editor.view = &view;
		editor.pointer.view = &view;
		editor.cursor = view.camera.target = {0.0, 0.0, FarthestPlace};
		ASSERT_TRUE(editor.commands.Run("add.entity"));
		ASSERT_TRUE(editor.Active());
		EXPECT_LE(editor.Active()->placement.origin.z, FarthestPlace);
	}
}
