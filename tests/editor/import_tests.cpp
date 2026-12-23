#include "editor/import_map.h"
#include "editor/import_shape.h"
#include "editor/import_text.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <map>
#include <random>
#include <set>

using namespace gmx::editor;
using gmx::math::Vector3d;

namespace
{
	const Section* Find(const Section& section, std::string_view name)
	{
		const auto place = std::ranges::find_if(section.sections, [&](const Section& inside) { return inside.name == name; });
		return place != section.sections.end() ? &*place : nullptr;
	}

	/// Null for none
	const std::string* Value(const Settings& settings, std::string_view key)
	{
		const auto place = std::ranges::find_if(settings, [&](const auto& setting) { return setting.first == key; });
		return place != settings.end() ? &place->second.Str() : nullptr;
	}
	std::string ValueOf(const Object& object, std::string_view key)
	{
		const auto* value = object.settings ? Value(*object.settings, key) : nullptr;
		return value ? *value : "(none)";
	}

	ImportedMap Import(std::string_view text, const std::vector<std::uint8_t>& meshes = {})
	{
		auto map = ImportMap(text, meshes);
		EXPECT_TRUE(map) << map.error();
		return map ? std::move(*map) : ImportedMap();
	}

	std::vector<ObjectPtr> All(const Table& objects)
	{
		std::vector<ObjectPtr> all;
		objects.ForEach([&](const ObjectPtr& object) { all.push_back(object); });
		return all;
	}

	template <class Fn>
	ObjectPtr Only(const Table& objects, Fn&& fn)
	{
		ObjectPtr only;
		objects.ForEach([&](const ObjectPtr& object) {
			if (!fn(*object))
				return;
			EXPECT_FALSE(only);
			only = object;
		});
		EXPECT_TRUE(only);
		return only ? only : std::make_shared<const Object>();
	}
	template <class T>
	ObjectPtr OnlyWith(const Table& objects)
	{
		return Only(objects, [](const Object& object) { return std::holds_alternative<T>(object.shape); });
	}
	ObjectPtr OnlyNamed(const Table& objects, std::string_view name)
	{
		return Only(objects, [&](const Object& object) { return object.name == name; });
	}

	std::string Number(double value) { return std::format("{}", value); }
	std::string PlaneText(const std::array<Vector3d, 3>& points)
	{
		std::string text;
		for (const auto& point : points)
			text += (text.empty() ? "(" : " (") + Number(point.x) + " " + Number(point.y) + " " + Number(point.z) + ")";
		return text;
	}
	std::string SideText(int id, const std::array<Vector3d, 3>& points, std::string_view material = "dev/a", std::string_view more = "")
	{
		return std::format("side {{ \"id\" \"{}\" \"plane\" \"{}\" \"material\" \"{}\" \"uaxis\" \"[1 0 0 16] 0.25\" \"vaxis\" \"[0 -0.6 -0.8 -3.5] 0.5\" "
			"\"rotation\" \"30\" \"lightmapscale\" \"32\" \"smoothing_groups\" \"5\" {} }}\n", id, PlaneText(points), material, more);
	}

	/// Top, bottom, left, right, back and front, as Hammer writes a block
	std::vector<std::array<Vector3d, 3>> BoxPlanes(const Vector3d& low, const Vector3d& high)
	{
		return {
			{{{low.x, high.y, high.z}, {high.x, high.y, high.z}, {high.x, low.y, high.z}}},
			{{{low.x, low.y, low.z}, {high.x, low.y, low.z}, {high.x, high.y, low.z}}},
			{{{low.x, high.y, high.z}, {low.x, low.y, high.z}, {low.x, low.y, low.z}}},
			{{{high.x, high.y, low.z}, {high.x, low.y, low.z}, {high.x, low.y, high.z}}},
			{{{high.x, high.y, high.z}, {low.x, high.y, high.z}, {low.x, high.y, low.z}}},
			{{{high.x, low.y, low.z}, {low.x, low.y, low.z}, {low.x, low.y, high.z}}},
		};
	}
	std::string BoxText(int id, const Vector3d& low, const Vector3d& high, int firstSide, std::string_view more = "", std::string_view firstSideMore = "")
	{
		auto text = std::format("solid {{ \"id\" \"{}\" {}\n", id, more);
		for (const auto& plane : BoxPlanes(low, high))
			text += SideText(firstSide++, plane, "dev/a", std::exchange(firstSideMore, ""));
		return text + "}\n";
	}

	Vector3d PlacedAt(const Object& object, const hammermesh::MeshData& mesh, std::uint32_t vertex)
	{
		const auto& at = mesh.positions[vertex];
		return object.placement.origin + Vector3d(at.x, at.y, at.z);
	}

	/// Every edge has a face on both sides, running opposite ways
	void ExpectClosed(const hammermesh::MeshData& mesh)
	{
		std::map<std::pair<std::uint32_t, std::uint32_t>, int> edges;
		for (std::uint32_t f = 0; f < mesh.FaceCount(); ++f)
		{
			for (std::uint32_t k = 0; k < mesh.FaceSize(f); ++k)
				++edges[{mesh.cornerVerts[mesh.FaceStart(f) + k], mesh.cornerVerts[mesh.FaceStart(f) + (k + 1) % mesh.FaceSize(f)]}];
		}
		for (const auto& [edge, count] : edges)
		{
			EXPECT_EQ(count, 1);
			EXPECT_TRUE(edges.contains({edge.second, edge.first}));
		}
	}

	/// A plane as vbsp makes it of a side's three points, facing out
	std::pair<Vector3d, double> OutwardPlane(const std::array<Vector3d, 3>& points)
	{
		auto normal = Cross(points[0] - points[1], points[2] - points[1]);
		normal /= Length(normal);
		return {normal, Dot(normal, points[0])};
	}

	struct TemporaryFolder
	{
		std::filesystem::path path = std::filesystem::temp_directory_path() / ("gmx_import_" + Id::New().Text());

		TemporaryFolder() { std::filesystem::create_directories(path); }
		~TemporaryFolder()
		{
			std::error_code error;
			std::filesystem::remove_all(path, error);
		}
		void Write(const std::filesystem::path& name, std::string_view text) const
		{
			std::filesystem::create_directories((path / name).parent_path());
			std::ofstream(path / name, std::ios::binary).write(text.data(), static_cast<std::streamsize>(text.size()));
		}
		void Write(const std::filesystem::path& name, const std::vector<std::uint8_t>& bytes) const
		{
			Write(name, std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
		}
	};

	hammermesh::Curve CurveOf(int id, const std::vector<Vector3d>& points, hammermesh::Collision collision = hammermesh::CollisionFull)
	{
		hammermesh::Curve curve;
		curve.id = id;
		curve.collision = collision;
		curve.data.materials = {"road/asphalt"};
		for (const auto& at : points)
		{
			hammermesh::CurvePoint point{};
			for (int axis = 0; axis < 3; ++axis)
			{
				point.position[axis] = at[axis];
				point.handles[0][axis] = at[axis] - 1.25;
				point.handles[1][axis] = at[axis] + 3.7;
			}
			point.radius = 1.0f;
			curve.data.points.push_back(point);
		}
		curve.data.splines = {{0, static_cast<std::uint32_t>(points.size()), hammermesh::BezierSpline, 0, 0, 12}};
		return curve;
	}

	hammermesh::Mesh MeshOf(int id, const std::vector<Vector3d>& points)
	{
		hammermesh::Mesh mesh;
		mesh.id = id;
		mesh.data.materials = {"dev/b"};
		for (const auto& at : points)
			mesh.data.positions.push_back({at.x, at.y, at.z});
		for (std::uint32_t v = 0; v + 2 < points.size(); ++v)
		{
			mesh.data.faceFirst.push_back(mesh.data.CornerCount());
			mesh.data.faceSize.push_back(3);
			for (std::uint32_t k = 0; k < 3; ++k)
				mesh.data.cornerVerts.push_back(v + k);
		}
		hammermesh::RebuildEdges(mesh.data);
		return mesh;
	}

	/// Roads and the like: far from 0, with every bit of a double in use
	std::vector<Vector3d> RandomPoints(std::mt19937& random, double far, double size, int count)
	{
		std::uniform_real_distribution<double> middle(-far, far), offset(-size, size);
		const Vector3d center(middle(random), middle(random), middle(random));
		std::vector<Vector3d> points;
		for (int i = 0; i < count; ++i)
			points.push_back(center + Vector3d(offset(random), offset(random), offset(random)));
		return points;
	}
}

TEST(EditorImport, ReadsText)
{
	const auto items = vmf::Read("// a comment\r\nworld\r\n{\r\n\t\"id\" \"1\"\r\n\t\"empty\" \"\"\r\n\tinner { key value }\r\n}\r\nother{}");
	ASSERT_TRUE(items) << items.error();
	ASSERT_EQ(items->size(), 6u);
	EXPECT_EQ((*items)[0].name, "world");
	EXPECT_EQ((*items)[0].end, 5u);
	EXPECT_EQ((*items)[2].value, "");
	EXPECT_EQ((*items)[4].value, "value");
	EXPECT_TRUE((*items)[5].IsChunk());
	EXPECT_TRUE(vmf::Read("")->empty());

	EXPECT_EQ(vmf::Read("a\n{\n\"b\" \"c\n}").error(), "line 3: a \" is never closed");
	EXPECT_EQ(vmf::Read("a\n{\n").error(), "line 3: the file ends inside \"a\"");
	EXPECT_EQ(vmf::Read("}").error(), "line 1: a } too many");
	EXPECT_EQ(vmf::Read("a { b }").error(), "line 1: \"b\" has no value");
	std::string deep;
	for (int i = 0; i < 1000; ++i)
		deep += "a {";
	EXPECT_FALSE(vmf::Read(deep));

	double three[3] = {};
	EXPECT_TRUE(vmf::OnlyNumbers("[1 -2.5e3 +7]", three));
	EXPECT_EQ(three[1], -2500.0);
	EXPECT_EQ(three[2], 7.0);
	EXPECT_FALSE(vmf::OnlyNumbers("1 2", three));
	EXPECT_FALSE(vmf::OnlyNumbers("1 2 3 4", three));
	EXPECT_FALSE(vmf::OnlyNumbers("1 2 nan", three));
}

TEST(EditorImport, ABlockBecomesAMesh)
{
	const Vector3d low(-12345678.25, 100.5, -64.0), high(-12345550.25, 611.0, 0.125);
	const auto map = Import("world { \"id\" \"1\" " + BoxText(7, low, high, 20) + "}");
	EXPECT_TRUE(map.warnings.empty());
	const auto object = OnlyWith<MeshPtr>(map.objects);
	const auto& mesh = *std::get<MeshPtr>(object->shape);
	ASSERT_EQ(mesh.VertexCount(), 8u);
	ASSERT_EQ(mesh.FaceCount(), 6u);
	EXPECT_EQ(mesh.EdgeCount(), 12u);
	ExpectClosed(mesh);
	std::set<std::array<double, 3>> corners;
	for (std::uint32_t v = 0; v < 8; ++v)
	{
		const auto at = PlacedAt(*object, mesh, v);
		corners.insert({at.x, at.y, at.z});
	}
	for (double x : {low.x, high.x})
	{
		for (double y : {low.y, high.y})
		{
			for (double z : {low.z, high.z})
				EXPECT_TRUE(corners.contains({x, y, z}));
		}
	}

	const auto planes = BoxPlanes(low, high);
	for (std::uint32_t f = 0; f < 6; ++f)
	{
		// in the sides' order, clockwise from outside
		const auto [normal, dist] = OutwardPlane(planes[f]);
		std::array<Vector3d, 3> points;
		for (std::uint32_t k = 0; k < 3; ++k)
			points[k] = PlacedAt(*object, mesh, mesh.cornerVerts[mesh.FaceStart(f) + k]);
		EXPECT_EQ(OutwardPlane(points).first, normal);
		EXPECT_EQ(mesh.LightmapScale(f), 32);
		EXPECT_EQ(mesh.Smoothing(f), 5u);
		const auto& mapping = mesh.Mapping(f);
		EXPECT_EQ(mapping.mapping, hammermesh::BrushMapping);
		EXPECT_EQ(mapping.rotation, 30.0f);
		// the texture is where it was
		for (std::uint32_t k = 0; k < 4; ++k)
		{
			const auto vertex = mesh.cornerVerts[mesh.FaceStart(f) + k];
			const auto at = PlacedAt(*object, mesh, vertex);
			double u = 0.0, v = 0.0;
			hammermesh::BrushTexel(mapping, &mesh.positions[vertex].x, u, v);
			EXPECT_NEAR(std::remainder(u - (at.x / 0.25 + 16.0), MostTexels), 0.0, 0.01);
			EXPECT_NEAR(std::remainder(v - ((at.y * -0.6 + at.z * -0.8) / 0.5 - 3.5), MostTexels), 0.0, 0.01);
		}
	}
}

// Solids of random planes, near 0 and far off, against the rules vbsp clips by
TEST(EditorImport, RandomSolidsAreClosed)
{
	std::mt19937 random(11);
	std::normal_distribution<double> direction;
	std::uniform_real_distribution<double> distance(20.0, 400.0);
	int closed = 0;
	constexpr int Count = 400;
	for (int solid = 0; solid < Count; ++solid)
	{
		const double far = std::array{0.0, 1000.0, 300000.0, 9000000.0}[solid % 4];
		const Vector3d center(std::nearbyint(far * 0.77), std::nearbyint(-far * 0.31), std::nearbyint(far * 0.01));
		std::vector<std::array<Vector3d, 3>> planes;
		for (const auto& box : BoxPlanes(center - Vector3d(500.0, 500.0, 500.0), center + Vector3d(500.0, 500.0, 500.0)))
			planes.push_back(box);
		for (int i = static_cast<int>(random() % 10); i >= 0; --i)
		{
			Vector3d normal(direction(random), direction(random), direction(random));
			normal /= Length(normal);
			auto side = Cross(normal, std::abs(normal.z) < 0.7 ? Vector3d(0.0, 0.0, 1.0) : Vector3d(1.0, 0.0, 0.0));
			side /= Length(side);
			const auto up = Cross(side, normal);
			const auto at = center + normal * distance(random);
			std::array<Vector3d, 3> points{at + up * 90.0, at, at + side * 90.0};
			if (Dot(OutwardPlane(points).first, normal) < 0.0)
				std::swap(points[0], points[2]);
			planes.push_back(points);
		}
		std::string text = "world { solid { \"id\" \"1\" ";
		for (std::size_t p = 0; p < planes.size(); ++p)
			text += SideText(static_cast<int>(p) + 1, planes[p], "m" + std::to_string(p));
		const auto map = Import(text + "} }");
		const auto object = OnlyWith<MeshPtr>(map.objects);
		const auto& mesh = *std::get<MeshPtr>(object->shape);
		closed += map.warnings.empty();
		if (map.warnings.empty())
			ExpectClosed(mesh);
		for (std::uint32_t v = 0; v < mesh.VertexCount(); ++v)
		{
			for (const auto& plane : planes)
			{
				const auto [normal, dist] = OutwardPlane(plane);
				EXPECT_LT(Dot(PlacedAt(*object, mesh, v) - plane[0], normal), 0.03);
			}
		}
		std::size_t last = 0;
		for (std::uint32_t f = 0; f < mesh.FaceCount(); ++f)
		{
			// the side it came from, in order
			const auto side = static_cast<std::size_t>(std::stoi(mesh.materials[mesh.Material(f)].substr(1)));
			EXPECT_TRUE(f == 0 || side > last);
			last = side;
			const auto normal = OutwardPlane(planes[side]).first;
			Vector3d area;
			for (std::uint32_t k = 0; k < mesh.FaceSize(f); ++k)
			{
				const auto a = PlacedAt(*object, mesh, mesh.cornerVerts[mesh.FaceStart(f) + k]);
				const auto b = PlacedAt(*object, mesh, mesh.cornerVerts[mesh.FaceStart(f) + (k + 1) % mesh.FaceSize(f)]);
				EXPECT_NEAR(Dot(a - planes[side][0], normal), 0.0, 0.03);
				area += Cross(b - center, a - center);
			}
			EXPECT_GT(Dot(area, normal), 0.0);
		}
	}
	EXPECT_EQ(closed, Count);
}

TEST(EditorImport, SolidsThatDontCloseKeepTheirKeys)
{
	// one side short, then one with its planes facing in
	std::string open = "solid { \"id\" \"1\" ", inward = "solid { \"id\" \"2\" ";
	const auto planes = BoxPlanes({0.0, 0.0, 0.0}, {64.0, 64.0, 64.0});
	for (int p = 0; p < 6; ++p)
	{
		if (p)
			open += SideText(p, planes[p]);
		inward += SideText(10 + p, {planes[p][2], planes[p][1], planes[p][0]});
	}
	const auto map = Import("world { " + open + "}" + inward + "} }");
	ASSERT_EQ(map.objects.Size(), 2u);
	ASSERT_EQ(map.warnings.size(), 1u);
	for (const auto& object : All(map.objects))
	{
		EXPECT_TRUE(std::holds_alternative<std::monostate>(object->shape));
		EXPECT_NE(ValueOf(*object, "side/plane"), "(none)");
		EXPECT_NE(ValueOf(*object, "side#5/uaxis"), "(none)");
	}
}

TEST(EditorImport, DisplacementsBecomeTheirPoints)
{
	std::string info = "dispinfo { \"power\" \"2\" \"startposition\" \"[1000 0 64]\" \"elevation\" \"0\" ";
	for (auto name : {"normals", "distances", "alphas"})
	{
		info += std::string(name) + " { ";
		for (int row = 0; row < 5; ++row)
		{
			info += "\"row" + std::to_string(row) + "\" \"";
			for (int column = 0; column < 5; ++column)
				info += name[0] == 'n' ? "0 0 1 " : name[0] == 'd' ? std::to_string(row * 10 + column) + " " : std::to_string(row * 50) + " ";
			info.back() = '"';
			info += " ";
		}
		info += "} ";
	}
	info += "triangle_tags { \"row0\" \"9 9\" } }";
	const auto map = Import("world { " + BoxText(3, {1000.0, 0.0, 0.0}, {1256.0, 256.0, 64.0}, 1, "", info) + "}");
	const auto object = OnlyWith<MeshPtr>(map.objects);
	const auto& mesh = *std::get<MeshPtr>(object->shape);
	ASSERT_EQ(mesh.VertexCount(), 25u);
	ASSERT_EQ(mesh.FaceCount(), 32u);
	for (std::uint32_t row = 0; row < 5; ++row)
	{
		for (std::uint32_t column = 0; column < 5; ++column)
		{
			// rows go along the winding from the start corner: up y here, columns along x
			const auto at = PlacedAt(*object, mesh, row * 5 + column);
			EXPECT_EQ(at, Vector3d(1000.0 + column * 64.0, row * 64.0, 64.0 + row * 10 + column));
			EXPECT_EQ(mesh.Colour(row * 5 + column).v[3], row * 50);
		}
	}
	for (std::uint32_t c = 0; c < mesh.CornerCount(); ++c)
	{
		const auto v = mesh.cornerVerts[c];
		EXPECT_NEAR(mesh.Uv(c).u, (1000.0 + v % 5 * 64.0) / 0.25 + 16.0, 0.01);
	}
	for (std::uint32_t f = 0; f < mesh.FaceCount(); ++f)
	{
		std::array<Vector3d, 3> points;
		for (std::uint32_t k = 0; k < 3; ++k)
			points[k] = PlacedAt(*object, mesh, mesh.cornerVerts[mesh.FaceStart(f) + k]);
		EXPECT_GT(OutwardPlane(points).first.z, 0.0);
	}
	EXPECT_EQ(ValueOf(*object, "side/dispinfo/power"), "2");
	EXPECT_EQ(ValueOf(*object, "side/dispinfo/triangle_tags/row0"), "9 9");
	EXPECT_EQ(ValueOf(*object, "side#2/material"), "dev/a");
}

TEST(EditorImport, Entities)
{
	const auto map = Import("world { \"id\" \"1\" " + BoxText(2, {0.0, 0.0, 0.0}, {8.0, 8.0, 8.0}, 1) + "}\n"
		"entity { \"id\" \"5\" \"classname\" \"info_overlay\" \"origin\" \"0.1 -20000000.3 1e-3\" \"angles\" \"0 45 0\" \"sides\" \"3 12 99\" \"key\" \"a\" \"key\" \"b\" "
		"connections { \"OnUser1\" \"door,Open,,0.5,-1\" \"OnUser1\" \"lua\x1bRun\x1b""f(1, 2)\x1b""0\x1b""1\" \"OnUser2\" \"lua,Run,f(1, 2),0,1\" \"OnUser3\" \"odd\" } "
		"editor { \"color\" \"1 2 3\" \"logicalpos\" \"[0 1]\" } }\n"
		"entity { \"id\" \"6\" \"classname\" \"func_door\" \"origin\" \"100 0 4\" \"angles\" \"0 90 0\" " +
		BoxText(7, {96.0, 0.0, 0.0}, {104.0, 8.0, 8.0}, 7) + BoxText(8, {120.0, 0.0, 0.0}, {128.0, 8.0, 8.0}, 13) + "}\n"
		"entity { \"id\" \"9\" \"classname\" \"func_wall\" " + BoxText(10, {512.0, 0.0, 0.0}, {576.0, 8.0, 8.0}, 19) + "}");
	ASSERT_EQ(map.objects.Size(), 4u);
	const auto classed = [&](std::string_view name) { return Only(map.objects, [&](const Object& object) { return object.entity && object.entity->classname == name; }); };

	const auto overlay = classed("info_overlay");
	EXPECT_EQ(overlay->placement.origin, Vector3d(0.1, -20000000.3, 1e-3));
	EXPECT_EQ(overlay->placement.angles, Vector3d(0.0, 45.0, 0.0));
	const auto world = Only(map.objects, [](const Object& object) { return !object.entity; });
	const auto door = classed("func_door");
	const Settings keys{{"sides", world->id.Text() + ":2 " + door->id.Text() + ":5 99"}, {"key", "a"}, {"key", "b"}};
	EXPECT_EQ(overlay->entity->settings, keys);
	const std::vector<Output> outputs{{"OnUser1", "door", "Open", "", 0.5, -1}, {"OnUser1", "lua", "Run", "f(1, 2)", 0.0, 1}, {"OnUser2", "lua", "Run", "f(1, 2)", 0.0, 1}};
	EXPECT_EQ(overlay->entity->outputs, outputs);
	EXPECT_EQ(ValueOf(*overlay, "connections/OnUser3"), "odd");
	EXPECT_EQ(ValueOf(*overlay, "editor/logicalpos"), "[0 1]");
	EXPECT_EQ(ValueOf(*overlay, "noorigin"), "(none)");

	// one object of both its solids, turning where the entity does
	const auto& mesh = *std::get<MeshPtr>(door->shape);
	EXPECT_EQ(mesh.VertexCount(), 16u);
	EXPECT_EQ(mesh.FaceCount(), 12u);
	EXPECT_EQ(door->placement.origin, Vector3d(100.0, 0.0, 4.0));
	EXPECT_EQ(door->placement.angles, Vector3d());
	EXPECT_EQ(*Value(door->entity->settings, "angles"), "0 90 0");
	ExpectClosed(mesh);

	const auto wall = classed("func_wall");
	EXPECT_EQ(wall->placement.origin, Vector3d(544.0, 4.0, 4.0));
	EXPECT_EQ(ValueOf(*wall, "noorigin"), "1");
}

TEST(EditorImport, VisgroupsBecomeFolders)
{
	const auto map = Import("visgroups { visgroup { \"name\" \"Town\" \"visgroupid\" \"3\" \"color\" \"1 2 3\" visgroup { \"name\" \"Houses\" \"visgroupid\" \"4\" } } }\n"
		"world { group { \"id\" \"50\" editor { \"visgroupid\" \"3\" } } }\n"
		"entity { \"id\" \"1\" \"classname\" \"a\" editor { \"visgroupid\" \"4\" \"visgroupid\" \"3\" \"groupid\" \"50\" \"visgroupshown\" \"1\" } }\n"
		"hidden { entity { \"id\" \"2\" \"classname\" \"b\" } }\n"
		"entity { \"id\" \"3\" \"classname\" \"c\" editor { \"visgroupid\" \"77\" \"visgroupshown\" \"0\" } }");
	const auto town = OnlyNamed(map.objects, "Town"), houses = OnlyNamed(map.objects, "Houses");
	EXPECT_FALSE(town->folder);
	EXPECT_EQ(houses->folder, town->id);
	EXPECT_EQ(ValueOf(*town, "color"), "1 2 3");
	const auto classed = [&](std::string_view name) { return Only(map.objects, [&](const Object& object) { return object.entity && object.entity->classname == name; }); };
	EXPECT_EQ(classed("a")->folder, houses->id);
	EXPECT_EQ(ValueOf(*classed("a"), "folder"), town->id.Text());
	EXPECT_FALSE(classed("a")->hidden);
	EXPECT_TRUE(classed("b")->hidden);
	EXPECT_TRUE(classed("c")->hidden);
	EXPECT_FALSE(classed("c")->folder);
	EXPECT_EQ(ValueOf(*classed("c"), "editor/visgroupid"), "77");
	EXPECT_EQ(map.warnings.size(), 1u);
	// a group's id is what its objects have
	const auto* group = Find(*Find(map.settings, "world"), "group");
	ASSERT_TRUE(group);
	EXPECT_EQ(*Value(group->values, "id"), ValueOf(*classed("a"), "editor/groupid"));
	EXPECT_EQ(*Value(Find(*group, "editor")->values, "visgroupid"), town->id.Text());
}

TEST(EditorImport, PositionsComeBackExactly)
{
	std::mt19937 random(3);
	std::vector<hammermesh::Mesh> meshes;
	std::vector<hammermesh::Curve> curves;
	std::map<std::string, std::vector<Vector3d>> points;
	std::string text = "world { ";
	int id = 1;
	for (double far : {0.0, 10.0, 5000.0, 1e6, 3e7})
	{
		for (double size : {0.01, 1.0, 500.0, 60000.0})
		{
			for (int k = 0; k < 10; ++k, ++id)
			{
				const auto made = RandomPoints(random, far, size, 3 + k);
				points[std::to_string(id)] = made;
				const char* kind = "curve";
				if (k % 3 == 0)
				{
					curves.push_back(CurveOf(id, made));
				}
				else if (k % 3 == 1)
				{
					kind = "mesh";
					meshes.push_back(MeshOf(id, made));
				}
				else
				{
					kind = "mesh";
					hammermesh::Mesh copies;
					copies.id = id;
					copies.hasInstancing = true;
					copies.instancing.model = "models/a.mdl";
					for (const auto& at : made)
						copies.instancing.instances.push_back({{at.x, at.y, at.z}, {}, 1.0f});
					meshes.push_back(std::move(copies));
				}
				text += std::format("{} {{ \"id\" \"{}\" \"test\" \"{}\" }}\n", kind, id, id);
			}
		}
	}
	const auto map = Import(text + "}", hammermesh::Write(meshes, curves));
	EXPECT_TRUE(map.warnings.empty());
	EXPECT_EQ(map.objects.Size(), points.size());
	for (const auto& object : All(map.objects))
	{
		const auto& expected = points.at(ValueOf(*object, "test"));
		const auto& origin = object->placement.origin;
		std::vector<Vector3d> got;
		if (const auto* curve = std::get_if<CurvePtr>(&object->shape))
		{
			for (std::size_t i = 0; i < (*curve)->points.size(); ++i)
			{
				const auto point = (*curve)->points[i];
				got.push_back(origin + Vector3d(point.position[0], point.position[1], point.position[2]));
				for (int axis = 0; axis < 3; ++axis)
				{
					EXPECT_EQ(origin[axis] + point.handles[0][axis], expected[i][axis] - 1.25);
					EXPECT_EQ(origin[axis] + point.handles[1][axis], expected[i][axis] + 3.7);
				}
			}
		}
		else if (const auto* mesh = std::get_if<MeshPtr>(&object->shape))
		{
			for (std::uint32_t v = 0; v < (*mesh)->VertexCount(); ++v)
				got.push_back(PlacedAt(*object, **mesh, v));
		}
		else
		{
			for (const auto& copy : std::get<CopiesPtr>(object->shape)->instances)
				got.push_back(origin + Vector3d(copy.origin[0], copy.origin[1], copy.origin[2]));
		}
		EXPECT_EQ(got, expected);
	}
}

TEST(EditorImport, BuildingsPlantsAndMappings)
{
	auto buildings = MeshOf(1, {{1000.25, 0.0, 0.0}, {1010.0, 5.0, 0.0}, {1020.0, 0.0, 0.0}});
	buildings.hasBuildings = true;
	buildings.buildings.styles = {"house"};
	buildings.buildings.faces = {{300.0f, 0, hammermesh::RoofGabled, 0, 42}};
	hammermesh::Mesh plants;
	plants.id = 2;
	plants.hasFoliage = true;
	plants.foliage.origin[0] = 4096.5;
	plants.foliage.kinds = {"palm"};
	plants.foliage.points = {{{1.1f, 2.2f, 3.3f}, 200.0f, 0, 77}};
	auto mapped = MeshOf(3, {{8000000.0, 64.0, 0.0}, {8000100.0, 64.0, 0.0}, {8000000.0, 200.0, 0.0}, {8000050.0, 300.0, 0.0}});
	mapped.data.defaultMapping = {hammermesh::BrushMapping, {1.0f, 0.0f, 0.0f, 7.0f}, {0.0f, -1.0f, 0.0f, 0.0f}, {0.25f, 0.5f}, 0.0f};
	mapped.collision = hammermesh::CollisionNone;
	mapped.collisionMesh = MeshOf(0, {{0.0, 0.0, 0.0}, {1.0, 0.0, 0.0}, {0.0, 1.0, 0.0}}).data;
	const auto map = Import("world { mesh { \"id\" \"1\" } mesh { \"id\" \"2\" } mesh { \"id\" \"3\" } }", hammermesh::Write({buildings, plants, mapped}));

	const auto built = OnlyWith<BuildingsPtr>(map.objects);
	EXPECT_EQ(std::get<BuildingsPtr>(built->shape)->values.styles, buildings.buildings.styles);
	EXPECT_EQ(std::get<BuildingsPtr>(built->shape)->values.faces[0].seed, 42u);
	EXPECT_EQ(PlacedAt(*built, std::get<BuildingsPtr>(built->shape)->outlines, 0), Vector3d(1000.25, 0.0, 0.0));

	const auto planted = OnlyWith<PlantsPtr>(map.objects);
	EXPECT_EQ(planted->placement.origin, Vector3d(4096.5, 0.0, 0.0));
	EXPECT_EQ(std::get<PlantsPtr>(planted->shape)->origin[0], 0.0);
	EXPECT_EQ(std::get<PlantsPtr>(planted->shape)->points[0].position[1], 2.2f);

	const auto object = OnlyWith<MeshPtr>(map.objects);
	const auto& mesh = *std::get<MeshPtr>(object->shape);
	EXPECT_EQ(ValueOf(*object, "collision"), "none");
	for (std::uint32_t vertex = 0; vertex < mesh.VertexCount(); ++vertex)
	{
		const auto at = PlacedAt(*object, mesh, vertex);
		double u = 0.0, v = 0.0;
		hammermesh::BrushTexel(mesh.defaultMapping, &mesh.positions[vertex].x, u, v);
		EXPECT_NEAR(std::remainder(u - (at.x / 0.25 + 7.0), MostTexels), 0.0, 0.01);
		EXPECT_NEAR(std::remainder(v + at.y / 0.5, MostTexels), 0.0, 0.01);
	}
	ASSERT_EQ(map.leftovers.size(), 1u);
	EXPECT_EQ(map.leftovers[0].tag, "COLL");
	EXPECT_EQ(map.leftovers[0].object, object->id);
}

TEST(EditorImport, Heightmaps)
{
	hammermesh::Heightmap ground;
	ground.id = 9;
	ground.grid = {300, 256, 256, 0};
	hammermesh::HeightTile tile;
	tile.values.assign(256 * 256, 0.5f);
	tile.values[3] = 100.0f;
	ground.baked.push_back(tile);
	tile.channel = hammermesh::ChannelMaterial + 1;
	ground.baked.push_back(tile);
	hammermesh::HeightLayer heights, material;
	heights.id = 1;
	heights.sameAsBaked = true;
	material.id = 2;
	material.tiles = {tile};
	ground.layers = {heights, material};
	ground.cuts = {{0.0, 0.0, 0.0}, {1.0, 0.0, 0.0}, {0.0, 1.0, 0.0}};
	const auto map = Import("visgroups { visgroup { \"name\" \"Roads\" \"visgroupid\" \"8\" } } world { heightmap { \"id\" \"9\" \"origin\" \"0.1 118569.91979002673 0\" "
		"\"angles\" \"0 90 0\" \"size\" \"299 255\" \"spacing\" \"1\" layer { \"id\" \"1\" \"kind\" \"elevation\" } layer { \"id\" \"2\" \"kind\" \"noise\" } "
		"layer { \"id\" \"3\" \"kind\" \"leveltocurves\" \"curve\" \"12\" \"visgroup\" \"8\" \"mesh\" \"0\" } } curve { \"id\" \"12\" } }",
		hammermesh::Write({}, {CurveOf(12, {{0.0, 0.0, 0.0}, {1.0, 0.0, 0.0}})}, {ground}));
	EXPECT_TRUE(map.warnings.empty());
	const auto object = OnlyWith<HeightmapPtr>(map.objects);
	const auto& heightmap = *std::get<HeightmapPtr>(object->shape);
	EXPECT_EQ(object->placement.origin, Vector3d(0.1, 118569.91979002673, 0.0));
	EXPECT_EQ(object->placement.angles, Vector3d(0.0, 90.0, 0.0));
	EXPECT_EQ(ValueOf(*object, "size"), "299 255");
	ASSERT_EQ(heightmap.result.size(), 2u);
	ASSERT_EQ(heightmap.result[0]->Size(), tile.values.size());
	for (std::size_t i = 0; i < tile.values.size(); ++i)
		EXPECT_EQ((*heightmap.result[0])[i], tile.values[i]);
	ASSERT_EQ(heightmap.layers.size(), 3u);
	// what's the same is there once
	ASSERT_EQ(heightmap.layers[0].tiles.size(), 1u);
	EXPECT_EQ(heightmap.layers[0].tiles[0], heightmap.result[0]);
	EXPECT_EQ(heightmap.layers[1].tiles[0], heightmap.result[1]);
	EXPECT_EQ(*Value(heightmap.layers[2].settings, "curve"), OnlyWith<CurvePtr>(map.objects)->id.Text());
	EXPECT_EQ(*Value(heightmap.layers[2].settings, "visgroup"), OnlyNamed(map.objects, "Roads")->id.Text());
	EXPECT_EQ(*Value(heightmap.layers[2].settings, "mesh"), "0");
	ASSERT_EQ(map.leftovers.size(), 1u);
	EXPECT_EQ(map.leftovers[0].tag, "CUTS");
}

TEST(EditorImport, RegionsAndTheirReferences)
{
	const TemporaryFolder folder;
	folder.Write("map.vmf", "visgroups { visgroup { \"name\" \"Roads\" \"visgroupid\" \"1\" } } georeference { \"latitude\" \"33.29\" }\n"
		"world { curve { \"id\" \"2\" \"test\" \"profile\" } curve { \"id\" \"3\" \"test\" \"forward\" \"taperobject\" \"11\" } }");
	folder.Write("map.meshes", hammermesh::Write({}, {CurveOf(2, {{0.0, 0.0, 0.0}, {1.0, 0.0, 0.0}}), CurveOf(3, {{0.0, 0.0, 0.0}, {1.0, 0.0, 0.0}})}));
	folder.Write("map_regions/r_-1_0.vmf", "region { curve { \"id\" \"10\" \"test\" \"road\" \"bevelobject\" \"2\" editor { \"visgroupid\" \"1\" } } odd { \"thing\" \"1\" } }");
	folder.Write("map_regions/r_-1_0.meshes", hammermesh::Write({}, {CurveOf(10, {{0.0, 0.0, 0.0}, {1.0, 0.0, 0.0}})}));
	folder.Write("map_regions/r_0_0.vmf", "region { curve { \"id\" \"10\" \"test\" \"other road\" \"bevelobject\" \"11\" } curve { \"id\" \"11\" \"test\" \"near\" \"bevelobject\" \"404\" } }");
	folder.Write("map_regions/r_0_0.meshes", hammermesh::Write({}, {CurveOf(11, {{0.0, 0.0, 0.0}, {1.0, 0.0, 0.0}}), CurveOf(10, {{5.0, 0.0, 0.0}, {6.0, 0.0, 0.0}})}));
	folder.Write("map_regions/r_0_0.preview", "not a map");

	std::uint64_t last = 0, all = 0;
	const auto map = ImportMap(folder.path / "map.vmf", [&](std::uint64_t done, std::uint64_t total) {
		EXPECT_GE(done, last);
		last = done, all = total;
		return true;
	});
	ASSERT_TRUE(map) << map.error();
	EXPECT_EQ(last, all);
	const auto test = [&](std::string_view name) { return Only(map->objects, [&](const Object& object) { return ValueOf(object, "test") == name; }); };
	EXPECT_EQ(map->objects.Size(), 6u);
	EXPECT_EQ(ValueOf(*test("road"), "bevelobject"), test("profile")->id.Text());
	EXPECT_EQ(test("road")->folder, OnlyNamed(map->objects, "Roads")->id);
	EXPECT_EQ(ValueOf(*test("other road"), "bevelobject"), test("near")->id.Text());
	EXPECT_EQ(ValueOf(*test("forward"), "taperobject"), test("near")->id.Text());
	EXPECT_EQ(ValueOf(*test("near"), "bevelobject"), "404");
	EXPECT_EQ(test("other road")->placement.origin.x, 5.5);
	ASSERT_EQ(map->warnings.size(), 1u);
	EXPECT_EQ(map->warnings[0], "r_0_0: names of a curve that isn't there: 404");
	EXPECT_EQ(*Value(Find(map->settings, "georeference")->values, "latitude"), "33.29");
	const auto* region = Find(map->settings, "region");
	ASSERT_TRUE(region);
	EXPECT_EQ(*Value(region->values, "name"), "r_-1_0");
	EXPECT_EQ(*Value(Find(*region, "odd")->values, "thing"), "1");

	// the same again
	const auto again = ImportMap(folder.path / "map.vmf");
	ASSERT_TRUE(again);
	const auto first = All(map->objects), second = All(again->objects);
	ASSERT_EQ(first.size(), second.size());
	for (std::size_t i = 0; i < first.size(); ++i)
	{
		EXPECT_EQ(first[i]->id, second[i]->id);
		EXPECT_EQ(first[i]->placement, second[i]->placement);
		EXPECT_EQ(first[i]->settings ? *first[i]->settings : Settings(), second[i]->settings ? *second[i]->settings : Settings());
	}

	EXPECT_EQ(ImportMap(folder.path / "map.vmf", [](std::uint64_t, std::uint64_t) { return false; }).error(), "stopped");
	EXPECT_FALSE(ImportMap(folder.path / "nothing.vmf"));
	std::filesystem::remove(folder.path / "map_regions/r_0_0.meshes");
	EXPECT_EQ(ImportMap(folder.path / "map.vmf").error(), "r_0_0.vmf: its .meshes file isn't there");
	folder.Write("map_regions/r_0_0.meshes", "garbage");
	EXPECT_EQ(ImportMap(folder.path / "map.vmf").error(), "r_0_0.meshes: it isn't a meshes file");
}

TEST(EditorImport, ObjectsWithOneIdStayApart)
{
	const auto map = Import("world { } entity { \"id\" \"4\" \"classname\" \"a\" } entity { \"id\" \"4\" \"classname\" \"a\" } entity { \"classname\" \"a\" } entity { \"classname\" \"a\" }");
	EXPECT_EQ(map.objects.Size(), 4u);
}

// Every value is one of a kind, and has to turn up somewhere
TEST(EditorImport, NothingIsLost)
{
	int count = 0;
	const auto key = [&](std::string_view name) { return std::format("\"{}\" \"value{}\" ", name, ++count); };
	const auto chunk = [&](std::string_view name) { return std::string(name) + " { " + key("a") + key("a") + "deeper { " + key("b") + "} deeper { " + key("b") + "} } "; };
	const auto everything = [&] { return key("odd") + chunk("strange") + chunk("strange") + "editor { " + key("color") + key("tag") + key("tag") + chunk("inner") + "} "; };
	std::string text = key("root") + chunk("viewsettings") + chunk("viewsettings") + "visgroups { " + key("odd") + "visgroup { \"visgroupid\" \"1\" " + key("name") + key("color") + chunk("strange") + "} } ";
	text += "world { " + key("skyname") + chunk("strange") + "group { \"id\" \"3\" " + everything() + "} ";
	text += "hidden { " + key("odd") + BoxText(1, {0.0, 0.0, 0.0}, {8.0, 8.0, 8.0}, 1, everything(), key("contents") + chunk("strange")) + "} ";
	text += "solid { " + everything() + "side { " + key("plane") + key("material") + "} } ";
	text += "mesh { \"id\" \"1\" " + everything() + "modifiers { modifier { " + key("type") + "} modifier { " + key("type") + "} } } ";
	text += "curve { \"id\" \"1\" " + key("Sweep.width") + everything() + "} heightmap { \"id\" \"1\" " + key("size") + "layer { " + key("name") + chunk("strange") + "} " + everything() + "} } ";
	text += "entity { \"id\" \"1\" " + key("classname") + key("origin") + key("angles") + key("sides") + everything() + "connections { " + key("OnUser1") + "\"OnUser2\" \"value" + std::to_string(++count) +
		",Kill,,0,-1\" } " + BoxText(1, {0.0, 0.0, 0.0}, {8.0, 8.0, 8.0}, 7, everything(), key("flags")) + "curve { \"id\" \"2\" " + key("odd") + "} hidden { " + key("odd") + chunk("strange") + "} } ";
	auto curve = CurveOf(1, {{0.0, 0.0, 0.0}, {1.0, 0.0, 0.0}});
	curve.hasSettings = true;
	curve.settings = {{"uscale", "value" + std::to_string(++count)}, {"odd", "value" + std::to_string(++count)}};
	hammermesh::Heightmap ground;
	ground.id = 1;
	ground.grid = {2, 2, 256, 0};
	auto bytes = hammermesh::Write({MeshOf(1, {{0.0, 0.0, 0.0}, {1.0, 0.0, 0.0}, {0.0, 1.0, 0.0}})}, {curve, CurveOf(2, {{0.0, 0.0, 0.0}, {1.0, 0.0, 0.0}})}, {ground});
	for (char c : std::string_view("LATR\x03\0\0\0abc", 11))
		bytes.push_back(static_cast<std::uint8_t>(c));

	const auto map = Import(text, bytes);
	std::multiset<std::string> found;
	const auto settings = [&](const Settings& values) {
		for (const auto& [name, value] : values)
			found.insert(value.Str());
	};
	const std::function<void(const Section&)> section = [&](const Section& inside) {
		settings(inside.values);
		std::ranges::for_each(inside.sections, section);
	};
	section(map.settings);
	map.objects.ForEach([&](const ObjectPtr& object) {
		found.insert(object->name.Str());
		if (object->settings)
			settings(*object->settings);
		if (object->entity)
		{
			found.insert(object->entity->classname.Str());
			settings(object->entity->settings);
			for (const auto& output : object->entity->outputs)
				found.insert(output.target.Str());
		}
		if (const auto* heightmap = std::get_if<HeightmapPtr>(&object->shape))
		{
			for (const auto& layer : (*heightmap)->layers)
				settings(layer.settings);
		}
	});
	for (int i = 1; i <= count; ++i)
		EXPECT_EQ(found.count("value" + std::to_string(i)), 1u) << i;
	EXPECT_GT(count, 100);
	ASSERT_EQ(map.leftovers.size(), 1u);
	EXPECT_EQ(map.leftovers[0].tag, "LATR");
	EXPECT_EQ(map.leftovers[0].bytes.size(), 3u);
}

TEST(EditorImport, BrokenFilesDontCrash)
{
	std::mt19937 random(9);
	const std::string text = "visgroups { visgroup { \"name\" \"a\" \"visgroupid\" \"1\" } }\nworld {\n" + BoxText(1, {0.0, 0.0, 0.0}, {64.0, 64.0, 64.0}, 1) +
		"mesh { \"id\" \"1\" }\ncurve { \"id\" \"2\" \"bevelobject\" \"2\" }\nheightmap { \"id\" \"3\" layer { \"id\" \"1\" } } }\n"
		"entity { \"id\" \"1\" \"classname\" \"a\" \"sides\" \"1 2\" connections { \"a\" \"b,c,d,0,1\" } }";
	hammermesh::Heightmap ground;
	ground.id = 3;
	ground.grid = {16, 16, 16, 0};
	hammermesh::HeightTile tile;
	tile.values.assign(256, 1.0f);
	ground.baked = {tile};
	ground.layers.resize(1);
	ground.layers[0].id = 1;
	ground.layers[0].tiles = {tile};
	auto buildings = MeshOf(1, {{0.0, 0.0, 0.0}, {1.0, 0.0, 0.0}, {0.0, 1.0, 0.0}});
	buildings.hasBuildings = buildings.hasFoliage = true;
	buildings.buildings.styles = buildings.foliage.kinds = {"a"};
	buildings.buildings.faces.resize(1);
	buildings.foliage.points.resize(5);
	const auto meshes = hammermesh::Write({buildings}, {CurveOf(2, {{0.0, 0.0, 0.0}, {1.0, 0.0, 0.0}})}, {ground});
	ASSERT_TRUE(ImportMap(text, meshes));

	for (std::size_t length = 0; length < text.size(); ++length)
	{
		const auto start = std::string_view(text).substr(0, length);
		const auto map = ImportMap(start, meshes);
		if (std::ranges::count(start, '{') != std::ranges::count(start, '}') || !start.contains("world"))
		{
			EXPECT_FALSE(map) << length;
		}
	}
	for (std::size_t length = 1; length < meshes.size(); ++length)
		(void)ImportMap(text, std::span(meshes).first(length));
	EXPECT_FALSE(ImportMap(text, std::span(meshes).first(meshes.size() / 2)));
	for (int i = 0; i < 20000; ++i)
	{
		auto changedText = text;
		auto changedMeshes = meshes;
		for (int k = static_cast<int>(random() % 3); k >= 0; --k)
		{
			if (i % 2)
				changedText[random() % changedText.size()] = "\"{} \n0a9-.e"[random() % 11];
			else
				changedMeshes[random() % changedMeshes.size()] = static_cast<std::uint8_t>(random() % 2 ? random() : 255 * (random() % 2));
		}
		(void)ImportMap(changedText, changedMeshes);
	}
}
