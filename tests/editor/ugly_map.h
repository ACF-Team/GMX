#pragma once

#include "editor/document.h"
#include "editor/edit_mesh.h"
#include "editor_qt/logic/sample.h"

#include <cmath>
#include <memory>
#include <numbers>
#include <set>
#include <string_view>
#include <utility>
#include <vector>

// A map with one of everything, and the meshes tools trip over

namespace gmx::editor
{
	using Face = std::vector<std::uint32_t>;

	inline hammermesh::MeshData MeshFrom(const std::vector<hammermesh::Double3>& points, const std::vector<Face>& faces)
	{
		hammermesh::MeshData mesh;
		mesh.materials = {"dev/dev_measuregeneric01", "brick/brickwall017a"};
		mesh.positions.assign(points);
		for (const auto& face : faces)
		{
			mesh.faceFirst.push_back(mesh.CornerCount());
			mesh.faceSize.push_back(static_cast<std::uint32_t>(face.size()));
			for (const auto vertex : face)
				mesh.cornerVerts.push_back(vertex);
		}
		mesh.defaultMapping = {hammermesh::BrushMapping, {1, 0, 0, 0}, {0, -1, 0, 0}, {0.25f, 0.25f}, 0};
		hammermesh::RebuildEdges(mesh);
		return mesh;
	}

	/// Closed, with triangles at its ends
	inline hammermesh::MeshData Ball(int sides, int rings, double radius)
	{
		std::vector<hammermesh::Double3> points{{0, 0, radius}};
		for (int ring = 1; ring < rings; ++ring)
		{
			const double down = std::numbers::pi * ring / rings;
			for (int side = 0; side < sides; ++side)
			{
				const double around = 2.0 * std::numbers::pi * side / sides;
				points.push_back({radius * std::sin(down) * std::cos(around), radius * std::sin(down) * std::sin(around), radius * std::cos(down)});
			}
		}
		points.push_back({0, 0, -radius});
		const auto at = [&](int ring, int side) { return static_cast<std::uint32_t>(1 + (ring - 1) * sides + side % sides); };
		std::vector<Face> faces;
		for (int side = 0; side < sides; ++side)
		{
			faces.push_back({0, at(1, side + 1), at(1, side)});
			for (int ring = 1; ring + 1 < rings; ++ring)
				faces.push_back({at(ring, side), at(ring, side + 1), at(ring + 1, side + 1), at(ring + 1, side)});
			faces.push_back({static_cast<std::uint32_t>(points.size() - 1), at(rings - 1, side), at(rings - 1, side + 1)});
		}
		return MeshFrom(points, faces);
	}

	/// Bumpy, without the faces in holes
	inline hammermesh::MeshData Sheet(int side, double size, const std::set<int>& holes = {})
	{
		std::vector<hammermesh::Double3> points;
		for (int y = 0; y <= side; ++y)
		{
			for (int x = 0; x <= side; ++x)
				points.push_back({x * size, y * size, size * 0.25 * ((x * y) % 3)});
		}
		std::vector<Face> faces;
		for (int i = 0; i < side * side; ++i)
		{
			const auto v = static_cast<std::uint32_t>(i / side * (side + 1) + i % side), up = v + static_cast<std::uint32_t>(side) + 1;
			if (!holes.contains(i))
				faces.push_back({v, up, up + 1, v + 1});
		}
		return MeshFrom(points, faces);
	}

	inline std::vector<std::pair<const char*, hammermesh::MeshData>> UglyMeshes()
	{
		std::vector<std::pair<const char*, hammermesh::MeshData>> meshes;
		meshes.emplace_back("box", *BoxMesh({-32, -32, -32}, {32, 32, 32}, {"dev/dev_measuregeneric01", "brick/brickwall017a"}));
		meshes.emplace_back("tiny", *BoxMesh({0, 0, 0}, {1.0e-3, 1.0e-3, 1.0e-3}, {"a"}));
		meshes.emplace_back("huge", *BoxMesh({-1.0e6, -1.0e6, -64}, {1.0e6, 1.0e6, 0}, {"a"}));
		meshes.emplace_back("ball", Ball(8, 6, 64));
		meshes.emplace_back("sheet with a hole", Sheet(4, 32, {5}));
		meshes.emplace_back("triangle", MeshFrom({{0, 0, 0}, {0, 64, 0}, {64, 0, 0}}, {{0, 1, 2}}));
		meshes.emplace_back("three faces on an edge", MeshFrom({{0, 0, 0}, {0, 0, 64}, {64, 0, 0}, {64, 0, 64}, {-64, 0, 0}, {-64, 0, 64}, {0, 64, 0}, {0, 64, 64}},
			{{0, 1, 3, 2}, {1, 0, 4, 5}, {0, 1, 7, 6}}));
		meshes.emplace_back("two on a vertex", MeshFrom({{0, 0, 0}, {0, 64, 0}, {64, 64, 0}, {0, -64, 0}, {-64, -64, 0}}, {{0, 1, 2}, {0, 3, 4}}));
		meshes.emplace_back("no area", MeshFrom({{0, 0, 0}, {0, 0, 0}, {64, 0, 0}, {128, 0, 0}, {0, 64, 0}}, {{0, 1, 2}, {0, 2, 3}, {0, 4, 3}}));
		std::vector<hammermesh::Double3> points;
		for (const double z : {0.0, 96.0})
		{
			for (const auto& [x, y] : {std::pair{0.0, 0.0}, {0.0, 128.0}, {64.0, 128.0}, {64.0, 64.0}, {128.0, 64.0}, {128.0, 0.0}})
				points.push_back({x, y, z});
		}
		std::vector<Face> faces{{5, 4, 3, 2, 1, 0}, {6, 7, 8, 9, 10, 11}};
		for (std::uint32_t i = 0; i < 6; ++i)
			faces.push_back({i, (i + 1) % 6, 6 + (i + 1) % 6, 6 + i});
		meshes.emplace_back("corner", MeshFrom(points, faces));

		auto hidden = Sheet(3, 16);
		hidden.SetFaceHidden(0, true);
		hidden.SetVertexHidden(0, true);
		hidden.SetFaceHidden(4, true);
		meshes.emplace_back("partly hidden", std::move(hidden));

		auto rich = Ball(6, 4, 48);
		rich.defaultMapping.mapping = hammermesh::UvMapping;
		for (std::uint32_t c = 0; c < rich.CornerCount(); ++c)
			rich.SetUv(c, {static_cast<float>(c % 7) * 16.0f, static_cast<float>(c % 5) * 16.0f});
		for (std::uint32_t f = 0; f < rich.FaceCount(); ++f)
		{
			rich.SetMaterial(f, f % 2);
			rich.SetSmoothing(f, 1u << (f % 3));
			rich.SetLightmapScale(f, f % 2 ? 16 : 8);
		}
		for (std::uint32_t v = 0; v < rich.VertexCount(); ++v)
		{
			rich.SetColour(v, {{static_cast<std::uint8_t>(v * 9), 128, 255, static_cast<std::uint8_t>(255 - v)}});
			rich.SetBlend(v, {{static_cast<std::uint8_t>(v), 0, 0, 0}});
		}
		rich.groups.push_back({"bend", {}});
		rich.SetWeight(rich.groups[0], 1, 0.75f);
		meshes.emplace_back("everything set", std::move(rich));

		auto open = EditMesh::From(MeshFrom({{0, 0, 0}, {0, 64, 0}, {64, 0, 0}, {128, 0, 0}, {128, 64, 0}, {200, 0, 0}}, {{0, 1, 2}}));
		open.AddEdge(2, 3);
		open.AddEdge(3, 4);
		meshes.emplace_back("loose parts", open.To());
		auto wire = EditMesh::From(MeshFrom({{0, 0, 0}, {0, 64, 0}, {64, 64, 0}, {64, 64, 64}}, {}));
		for (std::uint32_t v = 0; v + 1 < 4; ++v)
			wire.AddEdge(v + 1, v);
		meshes.emplace_back("only edges", wire.To());
		meshes.emplace_back("nothing", hammermesh::MeshData());
		return meshes;
	}

	inline Table UglyMap()
	{
		Document map;
		map.Do("Add", [](Document::Draft& draft) {
			Object outer, inner;
			outer.name = "outer";
			outer.id = Id::New();
			inner.name = "inner";
			inner.id = Id::New();
			inner.folder = outer.id;
			double x = 0.0;
			const auto put = [&](const char* name, Shape shape, auto&& change) {
				Object object;
				object.name = name;
				object.placement.origin = {x += 256.0, 0, 0};
				object.shape = std::move(shape);
				change(object);
				draft.Put(std::move(object));
			};
			for (auto& [name, mesh] : UglyMeshes())
			{
				put(name, std::make_shared<const hammermesh::MeshData>(std::move(mesh)), [&](Object& object) {
					if (object.name == "ball")
						object.folder = inner.id;
					if (object.name == "corner")
						object.placement.angles = {30, 45, 60}, object.folder = outer.id;
				});
			}
			const auto box = BoxMesh({-32, -32, -32}, {32, 32, 32}, {"dev/dev_measuregeneric01"});
			put("far away", box, [](Object& object) { object.placement = {{1.0e6, -1.0e6, 1.0e6}, {0, 33, 0}, {1, 1, 1}}; });
			put("mirrored", box, [](Object& object) { object.placement.scale = {-2, 1, 0.5}; });
			put("flat", box, [](Object& object) { object.placement.scale = {1, 1, 0}; });
			put("locked", box, [](Object& object) { object.locked = true; });
			put("hidden", box, [](Object& object) { object.hidden = true; });
			const auto entity = [](Entity made) { return std::make_shared<const Entity>(std::move(made)); };
			put("door", box, [&](Object& object) {
				object.entity = entity({"func_door", {{"targetname", "door"}, {"speed", "100"}, {"angles", "0 90 0"}}, {{"OnOpen", "relay", "Trigger", "", 0.0, -1}}});
			});
			put("relay", {}, [&](Object& object) { object.entity = entity({"logic_relay", {{"targetname", "relay"}}, {{"OnTrigger", "door", "Open", "", 1.0, 1}}}); });
			put("trigger", box, [&](Object& object) { object.entity = entity({"trigger_multiple", {}, {}}); });
			put("no such class", {}, [&](Object& object) { object.entity = entity({"nobody_knows", {{"a key", "a \"value\""}}, {}}); });

			hammermesh::CurveData curve;
			curve.materials = {"road"};
			curve.splines = {{0, 3, hammermesh::BezierSpline, 1, 0, 12}};
			for (int i = 0; i < 3; ++i)
				curve.points.push_back(PlainPoint({i * 64.0, 0, i * 8.0}));
			put("curve", std::make_shared<const Curve>(std::move(curve)), [](Object&) {});
			hammermesh::MeshInstancing copies;
			copies.model = "models/props_c17/oildrum001.mdl";
			copies.instances = {{{1, 2, 3}, {4, 5, 6}, 0.5f}};
			put("copies", std::make_shared<const hammermesh::MeshInstancing>(std::move(copies)), [](Object&) {});
			hammermesh::MeshFoliage plants;
			plants.kinds = {"palm"};
			plants.points.assign(20, {{1.5f, 2.25f, -0.1f}, 300.0f, 0, 65535});
			put("plants", std::make_shared<const hammermesh::MeshFoliage>(std::move(plants)), [](Object&) {});
			Heightmap ground;
			ground.grid = {17, 17, 256, 0};
			const std::vector<float> heights(17 * 17, 4.0f);
			ground.result = {std::make_shared<const HeightTile>(HeightTile::Of(0, 0, 0, heights))};
			put("ground", std::make_shared<const Heightmap>(std::move(ground)), [](Object&) {});
			draft.Put(std::move(outer));
			draft.Put(std::move(inner));
		});
		return map.Objects();
	}
}
