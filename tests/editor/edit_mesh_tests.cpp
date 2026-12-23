#include "editor/edit_mesh.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <map>
#include <numbers>
#include <random>
#include <set>

using namespace gmx::editor;
using gmx::math::Vector3d;
using hammermesh::MeshData;

namespace
{
	constexpr auto None = EditMesh::None;
	using Index = std::uint32_t;

	MeshData Make(const std::vector<Vector3d>& points, const std::vector<std::vector<Index>>& faces)
	{
		MeshData mesh;
		for (const auto& p : points)
			mesh.positions.push_back({p.x, p.y, p.z});
		for (const auto& face : faces)
		{
			mesh.faceFirst.push_back(mesh.CornerCount());
			mesh.faceSize.push_back(static_cast<Index>(face.size()));
			for (auto v : face)
				mesh.cornerVerts.push_back(v);
		}
		hammermesh::RebuildEdges(mesh);
		return mesh;
	}

	// 64 across, vertex number's bits are x, y and z
	MeshData Cube()
	{
		std::vector<Vector3d> points;
		for (int i = 0; i < 8; ++i)
			points.push_back({(i & 1) * 64.0, (i >> 1 & 1) * 64.0, (i >> 2) * 64.0});
		return Make(points, {{0, 1, 3, 2}, {4, 6, 7, 5}, {0, 4, 5, 1}, {2, 3, 7, 6}, {0, 2, 6, 4}, {1, 5, 7, 3}});
	}

	/// Squares facing up, vertex x + y * (width + 1), face x + y * width
	MeshData Grid(int width, int height)
	{
		std::vector<Vector3d> points;
		for (int y = 0; y <= height; ++y)
		{
			for (int x = 0; x <= width; ++x)
				points.push_back({x * 16.0, y * 16.0, 0.0});
		}
		std::vector<std::vector<Index>> faces;
		const Index row = width + 1;
		for (Index y = 0; y < Index(height); ++y)
		{
			for (Index x = 0; x < Index(width); ++x)
				faces.push_back({x + y * row, x + (y + 1) * row, x + 1 + (y + 1) * row, x + 1 + y * row});
		}
		return Make(points, faces);
	}

	/// Triangles round vertex 0, facing up
	MeshData Fan(int sides, bool closed = true)
	{
		std::vector<Vector3d> points{{}};
		std::vector<std::vector<Index>> faces;
		for (int i = 0; i < sides; ++i)
			points.push_back({32.0 * std::cos(i * 2 * std::numbers::pi / sides), 32.0 * std::sin(i * 2 * std::numbers::pi / sides), 0.0});
		for (int i = 0; i < sides - !closed; ++i)
			faces.push_back({0, Index((i + 1) % sides + 1), Index(i + 1)});
		return Make(points, faces);
	}

	/// Three squares on one edge, 0 to 1
	MeshData Fin()
	{
		return Make({{0, 0, 0}, {0, 0, 16}, {16, 0, 0}, {16, 0, 16}, {-16, 0, 0}, {-16, 0, 16}, {0, 16, 0}, {0, 16, 16}},
			{{0, 1, 3, 2}, {1, 0, 4, 5}, {0, 1, 7, 6}});
	}

	/// Every array there and all of it different
	void Dress(MeshData& mesh)
	{
		std::mt19937 engine(5);
		auto byte = [&] { return static_cast<std::uint8_t>(engine()); };
		mesh.materials = {"a", "b", "c"};
		mesh.groups = {{"one", {}}, {"none", {}}, {"two", {}}};
		for (Index v = 0; v < mesh.VertexCount(); ++v)
		{
			mesh.colours.push_back({{byte(), byte(), byte(), byte()}});
			mesh.blends.push_back({{byte(), byte(), byte(), 0}});
			mesh.hiddenVertices.push_back(0);
			mesh.groups[0].weights.push_back(engine() % 1000 / 999.0f);
			mesh.groups[2].weights.push_back(engine() % 1000 / 999.0f);
		}
		for (Index f = 0; f < mesh.FaceCount(); ++f)
		{
			mesh.faceMaterials.push_back(engine() % 3);
			auto mapping = mesh.defaultMapping;
			mapping.rotation = static_cast<float>(f);
			mesh.faceMappings.push_back(mapping);
			mesh.lightmapScales.push_back(1 + engine() % 64);
			mesh.smoothingGroups.push_back(engine());
			mesh.hiddenFaces.push_back(0);
		}
		// where the corner is, to see they stay right
		for (Index c = 0; c < mesh.CornerCount(); ++c)
		{
			const auto& p = mesh.positions[mesh.cornerVerts[c]];
			mesh.uvs.push_back({static_cast<float>(p.x + p.z * 3), static_cast<float>(p.y - p.z)});
		}
	}

	void ExpectSame(const MeshData& a, const MeshData& b)
	{
		EXPECT_TRUE(a.materials == b.materials);
		EXPECT_TRUE(a.positions == b.positions);
		EXPECT_TRUE(a.edges == b.edges);
		EXPECT_TRUE(a.faceFirst == b.faceFirst);
		EXPECT_TRUE(a.faceSize == b.faceSize);
		EXPECT_TRUE(a.cornerVerts == b.cornerVerts);
		EXPECT_TRUE(a.cornerEdges == b.cornerEdges);
		EXPECT_TRUE(a.colours == b.colours);
		EXPECT_TRUE(a.blends == b.blends);
		EXPECT_TRUE(a.hiddenVertices == b.hiddenVertices);
		EXPECT_TRUE(a.faceMaterials == b.faceMaterials);
		EXPECT_TRUE(a.faceMappings == b.faceMappings);
		EXPECT_TRUE(a.lightmapScales == b.lightmapScales);
		EXPECT_TRUE(a.smoothingGroups == b.smoothingGroups);
		EXPECT_TRUE(a.hiddenFaces == b.hiddenFaces);
		EXPECT_TRUE(a.uvs == b.uvs);
		EXPECT_TRUE(a.defaultMapping == b.defaultMapping);
		ASSERT_EQ(a.groups.size(), b.groups.size());
		for (std::size_t g = 0; g < a.groups.size(); ++g)
		{
			EXPECT_EQ(a.groups[g].name, b.groups[g].name);
			EXPECT_TRUE(a.groups[g].weights == b.groups[g].weights);
		}
	}

	/// All there is about a mesh by its own numbers, each face from its lowest vertex
	struct Picture
	{
		std::vector<std::tuple<Index, double, double, double, int, int, bool>> vertices;
		std::set<std::tuple<Index, Index, bool>> edges;
		std::map<Index, std::vector<std::tuple<Index, float, float>>> faces;
		std::map<Index, std::tuple<Index, float, int, Index, bool>> looks;

		bool operator==(const Picture&) const = default;
	};
	Picture PictureOf(const EditMesh& mesh)
	{
		Picture picture;
		for (auto v : mesh.Vertices())
		{
			const auto p = mesh.Position(v);
			picture.vertices.push_back({v, p.x, p.y, p.z, mesh.Colour(v).v[1], mesh.Blend(v).v[0], mesh.VertexSelected(v)});
		}
		for (auto e : mesh.Edges())
			picture.edges.insert({std::min(mesh.EdgeVertex(e, 0), mesh.EdgeVertex(e, 1)), std::max(mesh.EdgeVertex(e, 0), mesh.EdgeVertex(e, 1)), mesh.EdgeSelected(e)});
		for (auto f : mesh.Faces())
		{
			auto& corners = picture.faces[f];
			for (auto l : mesh.FaceLoops(f))
				corners.push_back({mesh.LoopVertex(l), mesh.Uv(l).u, mesh.Uv(l).v});
			std::ranges::rotate(corners, std::ranges::min_element(corners));
			picture.looks[f] = {mesh.Material(f), mesh.Mapping(f).rotation, mesh.LightmapScale(f), mesh.Smoothing(f), mesh.FaceSelected(f)};
		}
		return picture;
	}

	std::vector<Index> VerticesOf(const EditMesh& mesh, Index f)
	{
		std::vector<Index> vertices;
		for (auto v : mesh.FaceVertices(f))
			vertices.push_back(v);
		return vertices;
	}
	/// From the lowest
	std::vector<Index> Ring(const EditMesh& mesh, Index f)
	{
		auto vertices = VerticesOf(mesh, f);
		std::ranges::rotate(vertices, std::ranges::min_element(vertices));
		return vertices;
	}
	using Faces = std::vector<Index>;

	template <class Range>
	std::vector<Index> Sorted(Range&& range)
	{
		std::vector<Index> all;
		for (auto i : range)
			all.push_back(i);
		std::ranges::sort(all);
		return all;
	}

	double Area(const EditMesh& mesh)
	{
		double area = 0.0;
		for (auto f : mesh.Faces())
			area += mesh.FaceArea(f);
		return area;
	}
	/// Of the faces along z, those facing down taken off
	double AreaUp(const EditMesh& mesh)
	{
		double area = 0.0;
		for (auto f : mesh.Faces())
			area += mesh.FaceArea(f) * mesh.FaceNormal(f).z;
		return area;
	}

	/// Whether each uv is still where its corner is
	void ExpectUvsInPlace(const EditMesh& mesh)
	{
		for (auto f : mesh.Faces())
		{
			for (auto l : mesh.FaceLoops(f))
			{
				const auto p = mesh.Position(mesh.LoopVertex(l));
				EXPECT_NEAR(mesh.Uv(l).u, p.x + p.z * 3, 1e-3);
				EXPECT_NEAR(mesh.Uv(l).v, p.y - p.z, 1e-3);
			}
		}
	}

	/// What it gives is whole and says the same
	void ExpectGood(EditMesh& mesh)
	{
		ASSERT_EQ(mesh.Check(), "");
		for (auto corners : {EditMesh::Corners::Kept, EditMesh::Corners::InOrder})
		{
			EditMesh::Maps maps;
			const auto data = mesh.To(&maps, corners);
			ASSERT_EQ(data.VertexCount(), mesh.VertexCount());
			ASSERT_EQ(data.EdgeCount(), mesh.EdgeCount());
			ASSERT_EQ(data.FaceCount(), mesh.FaceCount());
			if (corners == EditMesh::Corners::InOrder)
			{
				ASSERT_EQ(data.CornerCount(), mesh.LoopCount());
				ASSERT_TRUE(hammermesh::CornersInOrder(data));
			}
			auto again = EditMesh::From(data);
			ASSERT_EQ(again.Check(), "");
			ASSERT_EQ(again.LeftOut(), 0u);
			ExpectSame(again.To(), data);
			for (auto v : mesh.Vertices())
			{
				const auto now = maps.vertices.New(v);
				ASSERT_LT(now, data.VertexCount());
				ASSERT_EQ(maps.vertices.Old(now), v);
				ASSERT_EQ(again.Position(now), mesh.Position(v));
				ASSERT_EQ(again.Colour(now).v[2], mesh.Colour(v).v[2]);
				for (std::size_t g = 0; g < mesh.GroupCount(); ++g)
					ASSERT_EQ(again.Weight(g, now), mesh.Weight(g, v));
			}
			for (auto e : mesh.Edges())
			{
				const auto now = maps.edges.New(e);
				ASSERT_EQ(maps.edges.Old(now), e);
				const auto& pair = data.edges[now];
				ASSERT_LT(pair.a, pair.b);
				ASSERT_EQ(again.FindEdge(maps.vertices.New(mesh.EdgeVertex(e, 0)), maps.vertices.New(mesh.EdgeVertex(e, 1))), now);
			}
			for (auto f : mesh.Faces())
			{
				const auto now = maps.faces.New(f);
				ASSERT_EQ(maps.faces.Old(now), f);
				ASSERT_EQ(data.FaceSize(now), mesh.FaceSize(f));
				ASSERT_EQ(data.Material(now), mesh.Material(f));
				ASSERT_EQ(data.Mapping(now).rotation, mesh.Mapping(f).rotation);
				ASSERT_EQ(data.LightmapScale(now), mesh.LightmapScale(f));
				ASSERT_EQ(data.Smoothing(now), mesh.Smoothing(f));
				auto c = data.FaceStart(now);
				for (auto l : mesh.FaceLoops(f))
				{
					ASSERT_EQ(maps.corners.New(l), c);
					ASSERT_EQ(maps.corners.Old(c), l);
					ASSERT_EQ(data.cornerVerts[c], maps.vertices.New(mesh.LoopVertex(l)));
					ASSERT_EQ(data.cornerEdges[c], maps.edges.New(mesh.LoopEdge(l)));
					ASSERT_EQ(data.Uv(c).u, mesh.Uv(l).u);
					ASSERT_EQ(data.Uv(c).v, mesh.Uv(l).v);
					++c;
				}
			}
		}
	}
}

TEST(EditMesh, GivesBackWhatItWasMadeFrom)
{
	std::vector<MeshData> meshes{MeshData(), Cube(), Grid(5, 4), Grid(200, 150), Fan(7), Fan(100), Fin(), Fan(5, false)};
	for (auto& plain : meshes)
	{
		for (const bool dressed : {false, true})
		{
			auto mesh = plain;
			if (dressed)
				Dress(mesh);
			for (const auto threads : {Threads::All, Threads::One})
			{
				auto edit = EditMesh::From(mesh, threads);
				ASSERT_EQ(edit.Check(), "");
				EXPECT_EQ(edit.LeftOut(), 0u);
				EXPECT_EQ(edit.VertexCount(), mesh.VertexCount());
				EXPECT_EQ(edit.EdgeCount(), mesh.EdgeCount());
				EXPECT_EQ(edit.FaceCount(), mesh.FaceCount());
				EXPECT_EQ(edit.LoopCount(), mesh.CornerCount());
				const auto back = edit.To(nullptr, EditMesh::Corners::InOrder, threads);
				ExpectSame(back, mesh);
				for (std::size_t p = 0; p < mesh.positions.PageCount(); ++p)
					EXPECT_TRUE(back.positions.SharesPage(mesh.positions, p));
				ExpectGood(edit);
			}
		}
	}
}

TEST(EditMesh, KeepsLooseEdgesAndVertices)
{
	auto mesh = Grid(2, 2);
	for (int i = 0; i < 4; ++i)
		mesh.positions.push_back({i * 8.0, 0, 100});
	mesh.edges.push_back({9, 10});
	mesh.edges.push_back({0, 11});
	auto edit = EditMesh::From(mesh);
	ExpectGood(edit);
	ExpectSame(edit.To(), mesh);
	EXPECT_EQ(edit.VertexEdge(12), None);
	EXPECT_TRUE(edit.IsWire(edit.FindEdge(9, 10)));
	EXPECT_FALSE(edit.IsVertexManifold(0));
	edit.RemoveFace(0);
	ExpectGood(edit);
	EXPECT_EQ(edit.VertexCount(), 13u);
	EXPECT_EQ(edit.EdgeCount(), 14u);
}

TEST(EditMesh, MakesEdgesThatAreMissing)
{
	auto bare = Cube();
	bare.edges.clear();
	bare.cornerEdges.clear();
	auto edit = EditMesh::From(bare);
	ExpectGood(edit);
	EXPECT_EQ(edit.EdgeCount(), 12u);

	auto wrong = Cube();
	wrong.cornerEdges.Set(5, 0);
	wrong.edges.push_back(wrong.edges[2]);
	wrong.edges.push_back({3, 3});
	wrong.edges.push_back({3, 900});
	// a loose one that's right
	wrong.edges.push_back({0, 7});
	edit = EditMesh::From(wrong);
	ExpectGood(edit);
	EXPECT_EQ(edit.EdgeCount(), 13u);
	EXPECT_EQ(edit.FindEdge(7, 0), 12u);
}

TEST(EditMesh, LeavesOutFacesThatCantBe)
{
	auto mesh = Make({{0, 0, 0}, {0, 16, 0}, {16, 16, 0}, {16, 0, 0}}, {{0, 1, 2, 3}, {0, 1}, {0, 1, 0, 2}, {0, 1, 2}});
	mesh.faceFirst.push_back(2000);
	mesh.faceSize.push_back(3);
	// the first one's corners again
	mesh.faceFirst.push_back(1);
	mesh.faceSize.push_back(3);
	mesh.faceFirst.push_back(4);
	mesh.faceSize.push_back(0xFFFFFFFF);
	auto edit = EditMesh::From(mesh);
	EXPECT_EQ(edit.Check(), "");
	EXPECT_EQ(edit.LeftOut(), 5u);
	EXPECT_EQ(edit.FaceCount(), 2u);
	edit.RemoveFace(0);
	ExpectGood(edit);
	mesh.cornerVerts.Set(0, 77);
	edit = EditMesh::From(mesh);
	EXPECT_EQ(edit.Check(), "");
	EXPECT_FALSE(edit.HasFace(0));
}

TEST(EditMesh, SharesPagesThatStayTheSame)
{
	auto mesh = Grid(300, 300);
	Dress(mesh);
	auto edit = EditMesh::From(mesh);
	edit.SetPosition(5, {1, 2, 3});
	auto moved = edit.To();
	EXPECT_FALSE(moved.positions.SharesPage(mesh.positions, 0));
	EXPECT_TRUE(moved.positions.SharesPage(mesh.positions, 1));
	EXPECT_TRUE(moved.cornerVerts.SharesPage(mesh.cornerVerts, 0));
	edit.RemoveVertex(20000);
	auto shared = [](const auto& a, const auto& b) {
		std::size_t count = 0;
		for (std::size_t p = 0; p < a.PageCount(); ++p)
			count += a.SharesPage(b, p);
		return a.PageCount() - count;
	};
	const auto after = edit.To(nullptr, EditMesh::Corners::Kept);
	EXPECT_LE(shared(after.positions, moved.positions), 2u);
	EXPECT_LE(shared(after.edges, moved.edges), 3u);
	EXPECT_LE(shared(after.faceMappings, moved.faceMappings), 3u);
	EXPECT_LE(shared(after.cornerVerts, moved.cornerVerts), 3u);
	EXPECT_LE(shared(after.uvs, moved.uvs), 2u);
	ExpectGood(edit);
}

TEST(EditMesh, CompactKeepsSelection)
{
	auto edit = EditMesh::From(Grid(3, 3));
	edit.SelectVertex(15, true);
	edit.SelectFace(8, true);
	edit.SelectEdge(edit.FindEdge(14, 15), true);
	edit.RemoveVertex(0);
	const auto maps = edit.Compact();
	EXPECT_EQ(edit.Check(), "");
	EXPECT_EQ(edit.VertexEnd(), 15u);
	EXPECT_EQ(maps.vertices.New(0), None);
	EXPECT_EQ(maps.vertices.New(15), 0u);
	EXPECT_TRUE(edit.VertexSelected(0));
	EXPECT_TRUE(edit.FaceSelected(maps.faces.New(8)));
	EXPECT_TRUE(edit.EdgeSelected(edit.FindEdge(0, 14)));
	EXPECT_EQ(Sorted(edit.Vertices()).size(), 15u);
	EXPECT_EQ(std::ranges::count_if(Sorted(edit.Edges()), [&](Index e) { return edit.EdgeSelected(e); }), 1);
}

TEST(EditMesh, WhatsRoundThings)
{
	auto edit = EditMesh::From(Grid(3, 3));
	EXPECT_EQ(Sorted(edit.VertexFaces(5)), (Faces{0, 1, 3, 4}));
	EXPECT_EQ(edit.VertexEdgeCount(5), 4u);
	EXPECT_EQ(edit.VertexEdgeCount(5, 3), 3u);
	EXPECT_EQ(edit.VertexFaceCount(5), 4u);
	EXPECT_EQ(Sorted(edit.VertexFaces(0)), (Faces{0}));
	EXPECT_EQ(Sorted(edit.EdgeFaces(edit.FindEdge(5, 6))), (Faces{1, 4}));
	EXPECT_EQ(VerticesOf(edit, 0), (Faces{0, 4, 5, 1}));
	EXPECT_EQ(edit.FindEdge(0, 5), None);
	EXPECT_EQ(edit.FindEdge(0, 0), None);
	EXPECT_EQ(edit.FindEdge(0, 999), None);
	EXPECT_EQ(edit.FindFace(Faces{5, 1, 0, 4}), 0u);
	EXPECT_EQ(edit.FindFace(Faces{4, 0, 1, 5}), 0u);
	EXPECT_EQ(edit.FindFace(Faces{4, 1, 0, 5}), None);
	EXPECT_EQ(edit.FindFace(Faces{4, 0, 1}), None);
	EXPECT_EQ(edit.FindFace(Faces{4, 0, 1, 5}, 0), None);
	EXPECT_EQ(edit.OppositeEdge(0, edit.FindEdge(0, 1)), edit.FindEdge(4, 5));
	EXPECT_EQ(edit.OppositeEdge(0, edit.FindEdge(5, 6)), None);
	EXPECT_TRUE(edit.IsBoundary(edit.FindEdge(0, 1)));
	EXPECT_TRUE(edit.IsManifold(edit.FindEdge(4, 5)));
	EXPECT_TRUE(edit.IsContinuous(edit.FindEdge(4, 5)));
	EXPECT_TRUE(edit.IsVertexManifold(0));
	EXPECT_TRUE(edit.IsVertexManifold(1));
	EXPECT_TRUE(edit.IsVertexManifold(5));
	EXPECT_TRUE(edit.IsVertexBoundary(1));
	EXPECT_FALSE(edit.IsVertexBoundary(5));
	edit.Flip(0);
	EXPECT_FALSE(edit.IsContinuous(edit.FindEdge(4, 5)));

	const auto fin = EditMesh::From(Fin());
	EXPECT_EQ(fin.EdgeFaceCount(fin.FindEdge(0, 1)), 3u);
	EXPECT_FALSE(fin.IsManifold(fin.FindEdge(0, 1)));
	EXPECT_FALSE(fin.IsVertexManifold(0));

	// two faces that only share a vertex
	const auto bow = EditMesh::From(Make({{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {-1, 0, 0}, {-1, -1, 0}}, {{0, 1, 2}, {0, 3, 4}}));
	EXPECT_FALSE(bow.IsVertexManifold(0));
	EXPECT_TRUE(bow.IsVertexManifold(1));
}

TEST(EditMesh, Shapes)
{
	auto cube = EditMesh::From(Cube());
	EXPECT_EQ(cube.FaceNormal(0), Vector3d(0, 0, -1));
	EXPECT_EQ(cube.FaceNormal(1), Vector3d(0, 0, 1));
	EXPECT_EQ(cube.FaceNormal(5), Vector3d(1, 0, 0));
	EXPECT_DOUBLE_EQ(cube.FaceArea(3), 64.0 * 64.0);
	EXPECT_EQ(cube.FaceCentre(1), Vector3d(32, 32, 64));
	const auto corner = cube.VertexNormal(7);
	EXPECT_NEAR(corner.x, 1 / std::sqrt(3.0), 1e-12);
	EXPECT_NEAR(corner.z, 1 / std::sqrt(3.0), 1e-12);
	for (auto e : cube.Edges())
		EXPECT_NEAR(*cube.EdgeFaceAngle(e), std::numbers::pi / 2, 1e-12);
	for (auto f : cube.Faces())
		cube.Flip(f);
	for (auto e : cube.Edges())
		EXPECT_NEAR(*cube.EdgeFaceAngle(e), -std::numbers::pi / 2, 1e-12);
	const auto grid = EditMesh::From(Grid(2, 1));
	EXPECT_EQ(grid.FaceNormal(0), Vector3d(0, 0, 1));
	EXPECT_EQ(grid.EdgeFaceAngle(grid.FindEdge(1, 4)), 0.0);
	EXPECT_EQ(grid.EdgeFaceAngle(grid.FindEdge(0, 1)), std::nullopt);
	std::vector<Index> triangles;
	grid.Triangulate(1, triangles);
	EXPECT_EQ(triangles.size(), 6u);
}

TEST(EditMesh, EdgeLoops)
{
	auto edges = [](const EditMesh& mesh, const std::vector<std::pair<Index, Index>>& pairs) {
		std::vector<Index> all;
		for (auto [a, b] : pairs)
			all.push_back(mesh.FindEdge(a, b));
		return all;
	};
	const auto grid = EditMesh::From(Grid(4, 4));
	// across the middle, from side to side
	auto loop = grid.WalkEdgeLoop(grid.FindEdge(11, 12));
	if (loop.front() != grid.FindEdge(10, 11))
		std::ranges::reverse(loop);
	EXPECT_EQ(loop, edges(grid, {{10, 11}, {11, 12}, {12, 13}, {13, 14}}));
	// all round the outside
	EXPECT_EQ(grid.WalkEdgeLoop(grid.FindEdge(0, 1)).size(), 16u);

	const auto cube = EditMesh::From(Cube());
	EXPECT_EQ(cube.WalkEdgeLoop(0).size(), 1u);

	// stops at the pole
	const auto fan = EditMesh::From(Fan(6));
	EXPECT_EQ(fan.WalkEdgeLoop(fan.FindEdge(0, 1)).size(), 1u);
	EXPECT_EQ(fan.WalkEdgeLoop(fan.FindEdge(1, 2)).size(), 6u);
	// straight through where four meet
	const auto four = EditMesh::From(Fan(4));
	EXPECT_EQ(Sorted(four.WalkEdgeLoop(four.FindEdge(0, 1))), Sorted(edges(four, {{0, 1}, {0, 3}})));

	// round one big face in a grid
	auto holed = EditMesh::From(Grid(6, 6));
	std::vector<Index> middle;
	for (Index y = 2; y < 4; ++y)
	{
		for (Index x = 2; x < 4; ++x)
			middle.push_back(x + y * 6);
	}
	EXPECT_EQ(holed.DissolveFaces(middle, false).size(), 1u);
	EXPECT_EQ(holed.FaceSize(middle[0]), 8u);
	EXPECT_EQ(Sorted(holed.WalkEdgeLoop(holed.FindEdge(16, 17))), Sorted(edges(holed, {{16, 17}, {17, 18}})));

	auto wire = EditMesh::From(MeshData());
	for (int i = 0; i < 5; ++i)
		wire.AddVertex({i * 8.0, 0, 0});
	for (auto [a, b] : {std::pair{0, 1}, {1, 2}, {1, 3}})
		wire.AddEdge(a, b);
	EXPECT_EQ(wire.WalkEdgeLoop(0).size(), 3u);

	auto hidden = EditMesh::From(Grid(4, 4));
	hidden.SetVertexHidden(14, true);
	EXPECT_EQ(hidden.WalkEdgeLoop(hidden.FindEdge(11, 12)).size(), 3u);
}

TEST(EditMesh, EdgeRings)
{
	const auto grid = EditMesh::From(Grid(4, 3));
	std::vector<Index> faces;
	auto ring = grid.WalkEdgeRing(grid.FindEdge(6, 11), &faces);
	ASSERT_EQ(ring.size(), 5u);
	ASSERT_EQ(faces.size(), 4u);
	auto touching = [](const EditMesh& mesh, const std::vector<Index>& ring, const std::vector<Index>& faces) {
		for (std::size_t i = 0; i < faces.size(); ++i)
			EXPECT_EQ(mesh.OppositeEdge(faces[i], ring[i]), ring[(i + 1) % ring.size()]);
	};
	touching(grid, ring, faces);
	EXPECT_EQ(Sorted(faces), (Faces{4, 5, 6, 7}));
	EXPECT_EQ(grid.WalkEdgeRing(grid.FindEdge(0, 5), &faces).size(), 5u);
	touching(grid, grid.WalkEdgeRing(grid.FindEdge(0, 5), &faces), faces);

	const auto cube = EditMesh::From(Cube());
	for (auto e : cube.Edges())
	{
		ring = cube.WalkEdgeRing(e, &faces);
		ASSERT_EQ(ring.size(), 4u);
		ASSERT_EQ(faces.size(), 4u);
		touching(cube, ring, faces);
	}
	const auto fan = EditMesh::From(Fan(6));
	EXPECT_EQ(fan.WalkEdgeRing(fan.FindEdge(0, 1), &faces).size(), 1u);
	EXPECT_TRUE(faces.empty());
	const auto fin = EditMesh::From(Fin());
	EXPECT_EQ(fin.WalkEdgeRing(fin.FindEdge(0, 1)).size(), 1u);
	EXPECT_EQ(fin.WalkEdgeRing(fin.FindEdge(2, 3)).size(), 1u);
	auto wire = EditMesh::From(MeshData());
	wire.AddVertex({});
	wire.AddVertex({1, 0, 0});
	wire.AddEdge(0, 1);
	EXPECT_EQ(wire.WalkEdgeRing(0).size(), 1u);
}

TEST(EditMesh, LinkedParts)
{
	auto edit = EditMesh::From(Grid(2, 2));
	const auto copies = edit.Duplicate({{}, {}, {0}});
	edit.AddVertex({});
	EXPECT_EQ(Sorted(edit.Linked(Faces{copies.to.vertices[1]})), Sorted(copies.to.vertices));
	std::vector<Index> parts;
	EXPECT_EQ(edit.Parts(parts), 3u);
	EXPECT_EQ(parts[0], parts[8]);
	EXPECT_NE(parts[0], parts[copies.to.vertices[0]]);
}

TEST(EditMesh, AddsThings)
{
	auto edit = EditMesh::From(Grid(1, 1));
	const auto v = edit.AddVertex({0, 0, 16}, 2);
	const auto e = edit.AddEdge(0, v);
	EXPECT_EQ(edit.AddEdge(v, 0), e);
	EXPECT_EQ(edit.AddEdge(v, v), None);
	EXPECT_EQ(edit.AddEdge(v, 99), None);
	const auto f = edit.AddFace(Faces{0, v, 1}, 0);
	ExpectGood(edit);
	EXPECT_EQ(edit.VertexEdgeCount(v), 2u);
	EXPECT_EQ(edit.EdgeFaceCount(e), 1u);
	EXPECT_EQ(VerticesOf(edit, f), (Faces{0, v, 1}));
	EXPECT_EQ(edit.AddFace(Faces{0, v}), None);
	EXPECT_EQ(edit.AddFace(Faces{0, v, 0}), None);
	EXPECT_EQ(edit.AddFace(Faces{0, v, 99}), None);
	// nothing made what isn't needed
	const auto data = edit.To();
	EXPECT_TRUE(data.colours.empty() && data.blends.empty() && data.uvs.empty() && data.faceMaterials.empty() && data.faceMappings.empty());

	auto mesh = Grid(1, 1);
	Dress(mesh);
	auto dressed = EditMesh::From(mesh);
	dressed.SelectFace(0, true);
	const auto like = dressed.AddVertex({}, 3);
	EXPECT_EQ(dressed.Colour(like).v[0], mesh.colours[3].v[0]);
	EXPECT_EQ(dressed.Weight(2, like), mesh.groups[2].weights[3]);
	const auto triangle = dressed.AddFace(Faces{0, like, 1}, 0, Faces{dressed.FindLoop(0, 0), None, dressed.FindLoop(0, 1)});
	ExpectGood(dressed);
	EXPECT_EQ(dressed.Material(triangle), mesh.faceMaterials[0]);
	EXPECT_TRUE(dressed.FaceSelected(triangle));
	EXPECT_EQ(dressed.Uv(dressed.FindLoop(triangle, 1)).u, 16.0f);
	EXPECT_EQ(dressed.Uv(dressed.FindLoop(triangle, like)).u, 0.0f);
}

TEST(EditMesh, RemovesThings)
{
	auto edit = EditMesh::From(Cube());
	edit.RemoveFace(0);
	ExpectGood(edit);
	EXPECT_EQ(edit.EdgeCount(), 12u);
	edit.RemoveEdge(edit.FindEdge(4, 5));
	ExpectGood(edit);
	EXPECT_EQ(edit.FaceCount(), 3u);
	EXPECT_EQ(edit.VertexCount(), 8u);
	edit.RemoveVertex(7);
	ExpectGood(edit);
	EXPECT_EQ(edit.VertexCount(), 7u);
	EXPECT_EQ(edit.FaceCount(), 1u);
	edit.RemoveVertex(7);
	edit.RemoveEdge(None);
	edit.RemoveFace(12345);
	// numbers aren't given again
	EXPECT_EQ(edit.AddVertex({}), 8u);
	ExpectGood(edit);

	using Removal = EditMesh::Removal;
	const EditMesh whole = EditMesh::From(Grid(3, 3));
	auto counts = [&](const EditMesh::Elements& what, Removal removal) {
		auto mesh = whole;
		mesh.Remove(what, removal);
		ExpectGood(mesh);
		return std::array{mesh.VertexCount(), mesh.EdgeCount(), mesh.FaceCount()};
	};
	EXPECT_EQ(counts({{0, 5}, {}, {}}, Removal::Vertices), (std::array{14u, 18u, 5u}));
	EXPECT_EQ(counts({{}, {whole.FindEdge(0, 1), whole.FindEdge(0, 4)}, {}}, Removal::Edges), (std::array{15u, 22u, 8u}));
	EXPECT_EQ(counts({{}, {}, {0, 4}}, Removal::Faces), (std::array{15u, 22u, 7u}));
	EXPECT_EQ(counts({{}, {whole.FindEdge(0, 1)}, {0, 4}}, Removal::OnlyEdgesAndFaces), (std::array{16u, 23u, 7u}));
	EXPECT_EQ(counts({{}, {}, {0, 4, 4}}, Removal::OnlyFaces), (std::array{16u, 24u, 7u}));
}

TEST(EditMesh, SplitsEdges)
{
	auto mesh = Fin();
	Dress(mesh);
	auto edit = EditMesh::From(mesh);
	const auto e = edit.FindEdge(0, 1);
	edit.SelectEdge(e, true);
	const auto [v, rest] = edit.SplitEdge(e, 1, 0.25);
	ExpectGood(edit);
	ExpectUvsInPlace(edit);
	EXPECT_EQ(edit.Position(v), Vector3d(0, 0, 12));
	EXPECT_EQ(edit.FindEdge(1, v), e);
	EXPECT_EQ(edit.FindEdge(0, v), rest);
	EXPECT_EQ(edit.EdgeFaceCount(e), 3u);
	EXPECT_EQ(edit.EdgeFaceCount(rest), 3u);
	EXPECT_TRUE(edit.EdgeSelected(rest) && edit.VertexSelected(v));
	EXPECT_NEAR(edit.Weight(0, v), mesh.groups[0].weights[1] * 0.75 + mesh.groups[0].weights[0] * 0.25, 1e-6);
	EXPECT_NEAR(edit.Colour(v).v[1], mesh.colours[1].v[1] * 0.75 + mesh.colours[0].v[1] * 0.25, 0.51);
	for (auto f : edit.Faces())
		EXPECT_EQ(edit.FaceSize(f), 5u);
	EXPECT_EQ(edit.SplitEdge(e, 0, 0.5).vertex, None);
	EXPECT_EQ(edit.SplitEdge(99, 0, 0.5).vertex, None);
	for (double t : {0.0, 1.0, -5.0, 7.0, std::nan("")})
	{
		const auto split = edit.SplitEdge(e, 1, t);
		EXPECT_EQ(edit.Position(split.vertex), t > 0.5 ? edit.Position(edit.OtherVertex(split.edge, split.vertex)) : edit.Position(1));
		ExpectGood(edit);
	}
}

TEST(EditMesh, SplitsFaces)
{
	auto mesh = Grid(1, 1);
	Dress(mesh);
	const auto whole = EditMesh::From(mesh);
	auto edit = whole;
	auto loop = [](const EditMesh& of, Index v) { return of.FindLoop(0, v); };
	const auto [f, e] = edit.SplitFace(loop(edit, 0), loop(edit, 3));
	ExpectGood(edit);
	ExpectUvsInPlace(edit);
	EXPECT_EQ(Ring(edit, f), (Faces{0, 2, 3}));
	EXPECT_EQ(Ring(edit, 0), (Faces{0, 3, 1}));
	EXPECT_EQ(edit.FindEdge(0, 3), e);
	EXPECT_EQ(edit.Material(f), edit.Material(0));
	EXPECT_NEAR(AreaUp(edit), 256.0, 1e-9);

	// along two vertices inside
	edit = whole;
	const auto a = edit.AddVertex({4, 8, 0}), b = edit.AddVertex({12, 10, 0});
	const auto cut = edit.SplitFace(loop(edit, 0), loop(edit, 3), Faces{a, b});
	ExpectGood(edit);
	ExpectUvsInPlace(edit);
	EXPECT_EQ(Ring(edit, cut.face), (Faces{0, 2, 3, b, a}));
	EXPECT_EQ(Ring(edit, 0), (Faces{0, a, b, 3, 1}));
	EXPECT_NEAR(AreaUp(edit), 256.0, 1e-9);

	// between neighbours, out and back
	edit = whole;
	const auto c = edit.AddVertex({8, 8, 0});
	EXPECT_NE(edit.SplitFace(loop(edit, 0), loop(edit, 2), Faces{c}).face, None);
	ExpectGood(edit);
	ExpectUvsInPlace(edit);
	EXPECT_EQ(edit.FaceSize(0), 5u);

	edit = whole;
	const auto before = PictureOf(edit);
	EXPECT_EQ(edit.SplitFace(loop(edit, 0), loop(edit, 2)).face, None);
	EXPECT_EQ(edit.SplitFace(loop(edit, 0), loop(edit, 0)).face, None);
	EXPECT_EQ(edit.SplitFace(loop(edit, 0), 99).face, None);
	EXPECT_EQ(edit.SplitFace(loop(edit, 0), loop(edit, 3), Faces{1}).face, None);
	EXPECT_EQ(edit.SplitFace(loop(edit, 0), loop(edit, 3), Faces{77}).face, None);
	EXPECT_EQ(PictureOf(edit), before);
}

TEST(EditMesh, CutsFacesAlongEdges)
{
	auto mesh = Grid(1, 1);
	Dress(mesh);
	const auto whole = EditMesh::From(mesh);
	// loose edges between points on the face, those under 4 its own corners
	auto cut = [&](const std::vector<Vector3d>& points, const std::vector<std::pair<Index, Index>>& lines, std::size_t parts, bool all = true) {
		auto edit = whole;
		for (const auto& p : points)
			edit.AddVertex(p);
		std::vector<Index> edges;
		for (auto [a, b] : lines)
			edges.push_back(edit.AddEdge(a, b));
		const auto before = PictureOf(edit);
		const auto faces = edit.CutFace(0, edges);
		ExpectGood(edit);
		EXPECT_EQ(faces.size(), parts);
		if (faces.empty())
			EXPECT_EQ(PictureOf(edit), before);
		else
			EXPECT_EQ(faces[0], 0u);
		EXPECT_NEAR(AreaUp(edit), 256.0, 1e-9);
		EXPECT_NEAR(Area(edit), 256.0, 1e-9);
		ExpectUvsInPlace(edit);
		if (all)
		{
			for (auto e : edges)
				EXPECT_EQ(edit.EdgeFaceCount(e), 2u);
		}
		return edit;
	};
	cut({}, {{0, 3}}, 2);
	cut({{8, 8, 0}}, {{0, 4}, {4, 3}}, 2);
	cut({{8, 8, 0}}, {{0, 4}, {1, 4}, {2, 4}, {3, 4}}, 4);
	cut({{4, 4, 0}, {12, 4, 0}, {12, 12, 0}, {4, 12, 0}}, {{4, 5}, {5, 6}, {6, 7}, {7, 4}}, 3);
	// one in another
	cut({{2, 2, 0}, {14, 2, 0}, {14, 14, 0}, {2, 14, 0}, {6, 6, 0}, {10, 6, 0}, {8, 10, 0}}, {{4, 5}, {5, 6}, {6, 7}, {7, 4}, {8, 9}, {9, 10}, {10, 8}}, 5);
	// two side by side
	cut({{2, 2, 0}, {6, 2, 0}, {4, 12, 0}, {10, 3, 0}, {14, 3, 0}, {12, 13, 0}}, {{4, 5}, {5, 6}, {6, 4}, {7, 8}, {8, 9}, {9, 7}}, 4);
	// touching a corner
	cut({{8, 4, 0}, {4, 8, 0}}, {{0, 4}, {4, 5}, {5, 0}}, 3);
	// two that touch each other
	cut({{8, 8, 0}, {12, 8, 0}, {12, 12, 0}, {4, 8, 0}, {4, 4, 0}}, {{4, 5}, {5, 6}, {6, 4}, {4, 7}, {7, 8}, {8, 4}}, 4);
	// a cut with a tail that goes nowhere, and only a tail
	cut({{8, 8, 0}, {10, 8, 0}}, {{0, 4}, {4, 3}, {4, 5}}, 2, false);
	cut({{8, 8, 0}}, {{0, 4}}, 0, false);
	// crossing each other
	cut({{4, 4, 0}, {12, 12, 0}, {4, 12, 0}, {12, 4, 0}}, {{0, 4}, {4, 5}, {5, 3}, {2, 6}, {6, 7}, {7, 1}}, 0, false);
	// outside it
	cut({{20, 4, 0}, {30, 4, 0}, {30, 12, 0}}, {{4, 5}, {5, 6}, {6, 4}}, 0, false);
	cut({{20, 4, 0}}, {{1, 4}, {4, 3}}, 0, false);
	auto edit = whole;
	EXPECT_TRUE(edit.CutFace(0, Faces{0, 1, 2, 900}).empty());
	EXPECT_TRUE(edit.CutFace(5, Faces{0}).empty());

	// a ring of many in a face that isn't convex
	auto big = EditMesh::From(Make({{0, 0, 0}, {0, 100, 0}, {100, 100, 0}, {100, 0, 0}, {60, 0, 0}, {60, 60, 0}, {40, 60, 0}, {40, 0, 0}}, {{0, 1, 2, 3, 4, 5, 6, 7}}));
	const double area = big.FaceArea(0);
	std::vector<Index> edges;
	for (const Vector3d at : {Vector3d(20, 30, 0), Vector3d(80, 30, 0), Vector3d(50, 80, 0)})
	{
		const auto first = big.VertexEnd();
		for (int i = 0; i < 40; ++i)
			big.AddVertex(at + Vector3d(std::cos(i * std::numbers::pi / 20), std::sin(i * std::numbers::pi / 20), 0) * 12.0);
		for (Index i = 0; i < 40; ++i)
			edges.push_back(big.AddEdge(first + i, first + (i + 1) % 40));
	}
	EXPECT_EQ(big.CutFace(0, edges).size(), 6u);
	ExpectGood(big);
	EXPECT_NEAR(AreaUp(big), area, 1e-6);
	EXPECT_NEAR(Area(big), area, 1e-6);
}

TEST(EditMesh, JoinsFaces)
{
	auto mesh = Grid(3, 3);
	Dress(mesh);
	auto edit = EditMesh::From(mesh);
	const auto loop = edit.FindLoop(4, 10);
	const auto joined = edit.JoinFaces(edit.FindEdge(5, 9));
	ExpectGood(edit);
	ExpectUvsInPlace(edit);
	EXPECT_EQ(edit.FaceCount(), 8u);
	EXPECT_EQ(edit.FaceSize(joined), 6u);
	// loops of the outline stay
	EXPECT_EQ(edit.LoopVertex(loop), 10u);
	EXPECT_EQ(edit.LoopFace(loop), joined);
	// two edges in a row, and the vertex between them
	const auto more = edit.JoinFaces(edit.FindEdge(5, 6));
	EXPECT_EQ(edit.FaceSize(more), 8u);
	const auto last = edit.JoinFaces(edit.FindEdge(1, 5));
	ExpectGood(edit);
	EXPECT_FALSE(edit.HasVertex(5));
	EXPECT_EQ(edit.FaceSize(last), 8u);
	EXPECT_NEAR(AreaUp(edit), 48.0 * 48.0, 1e-9);
	EXPECT_EQ(edit.JoinFaces(edit.FindEdge(0, 1)), None);

	// facing different ways
	auto turned = EditMesh::From(Grid(2, 1));
	turned.Flip(1);
	const auto one = turned.JoinFaces(turned.FindEdge(1, 4));
	ExpectGood(turned);
	EXPECT_EQ(turned.FaceSize(one), 6u);
	EXPECT_NEAR(std::abs(AreaUp(turned)), 512.0, 1e-9);

	// would touch themselves, or leave nothing
	auto fin = EditMesh::From(Fin());
	EXPECT_EQ(fin.JoinFaces(fin.FindEdge(0, 1)), None);
	auto ring = EditMesh::From(Grid(3, 3));
	ring.DissolveFaces(Faces{0, 1, 2, 5, 8, 7, 6});
	ring.RemoveFace(4);
	const auto before = PictureOf(ring);
	EXPECT_EQ(ring.JoinFaces(ring.FindEdge(4, 5)), None);
	EXPECT_EQ(PictureOf(ring), before);
	auto pillow = EditMesh::From(Make({{0, 0, 0}, {1, 0, 0}, {0, 1, 0}}, {{0, 1, 2}, {2, 1, 0}}));
	EXPECT_EQ(pillow.JoinFaces(0), None);
	ExpectGood(pillow);
}

TEST(EditMesh, JoinsEdges)
{
	auto mesh = Fin();
	Dress(mesh);
	auto edit = EditMesh::From(mesh);
	const auto split = edit.SplitEdge(edit.FindEdge(0, 1), 0, 0.5);
	const auto e = edit.JoinEdges(split.vertex);
	ExpectGood(edit);
	EXPECT_EQ(edit.FindEdge(0, 1), e);
	EXPECT_EQ(edit.EdgeFaceCount(e), 3u);
	EXPECT_EQ(edit.EdgeCount(), 10u);
	EXPECT_EQ(edit.JoinEdges(0), None);

	// a triangle's corner takes it along
	auto fan = EditMesh::From(Make({{0, 0, 0}, {1, 1, 0}, {1, 0, 0}}, {{0, 1, 2}}));
	EXPECT_NE(fan.JoinEdges(1), None);
	ExpectGood(fan);
	EXPECT_EQ(fan.FaceCount(), 0u);
	EXPECT_EQ(fan.EdgeCount(), 1u);
	// onto an edge that's there
	auto square = EditMesh::From(Grid(1, 1));
	const auto across = square.AddEdge(0, 3);
	EXPECT_EQ(square.JoinEdges(1), across);
	ExpectGood(square);
	EXPECT_EQ(Ring(square, 0), (Faces{0, 2, 3}));
}

TEST(EditMesh, Dissolves)
{
	auto mesh = Grid(3, 3);
	Dress(mesh);
	const auto whole = EditMesh::From(mesh);
	auto edit = whole;
	EXPECT_TRUE(edit.DissolveVertex(5));
	ExpectGood(edit);
	ExpectUvsInPlace(edit);
	EXPECT_EQ(edit.FaceCount(), 6u);
	EXPECT_EQ(edit.FaceSize(0), 8u);
	// on the side, and at a corner
	edit = whole;
	EXPECT_TRUE(edit.DissolveVertex(1));
	ExpectGood(edit);
	EXPECT_EQ(Ring(edit, 0), (Faces{0, 4, 5, 6, 2}));
	EXPECT_NE(edit.FindEdge(0, 2), None);
	EXPECT_TRUE(edit.DissolveVertex(15));
	EXPECT_EQ(edit.FaceSize(8), 3u);
	ExpectGood(edit);

	auto cube = EditMesh::From(Cube());
	cube.Flip(1);
	EXPECT_TRUE(cube.DissolveVertex(7));
	ExpectGood(cube);
	EXPECT_EQ(cube.FaceCount(), 4u);
	// a pyramid's top leaves the bottom
	auto pyramid = EditMesh::From(Make({{0, 0, 0}, {8, 0, 0}, {0, 8, 0}, {2, 2, 8}}, {{0, 1, 2}, {0, 3, 1}, {1, 3, 2}, {2, 3, 0}}));
	EXPECT_TRUE(pyramid.DissolveVertex(3));
	ExpectGood(pyramid);
	EXPECT_EQ(pyramid.FaceCount(), 1u);
	EXPECT_TRUE(pyramid.HasFace(0));
	auto fin = EditMesh::From(Fin());
	EXPECT_FALSE(fin.DissolveVertex(0));
	ExpectGood(fin);

	edit = whole;
	EXPECT_TRUE(edit.DissolveEdge(edit.FindEdge(1, 5)));
	ExpectGood(edit);
	EXPECT_FALSE(edit.HasVertex(1));
	EXPECT_TRUE(edit.HasVertex(5));
	EXPECT_FALSE(edit.DissolveEdge(edit.FindEdge(0, 2)));
	// two triangles
	auto square = EditMesh::From(Make({{0, 0, 0}, {0, 8, 0}, {8, 8, 0}, {8, 0, 0}}, {{0, 1, 2}, {0, 2, 3}}));
	EXPECT_TRUE(square.DissolveEdge(square.FindEdge(0, 2)));
	EXPECT_EQ(Ring(square, 0), (Faces{0, 1, 2, 3}));
	ExpectGood(square);

	edit = whole;
	auto joined = edit.DissolveFaces(Faces{0, 1, 3, 4, 8, 8, 77});
	ExpectGood(edit);
	ExpectUvsInPlace(edit);
	EXPECT_EQ(joined, (Faces{0}));
	EXPECT_EQ(edit.FaceSize(0), 8u);
	EXPECT_FALSE(edit.HasVertex(5));
	edit = whole;
	joined = edit.DissolveFaces(Faces{0, 1, 3, 4}, true);
	ExpectGood(edit);
	EXPECT_EQ(Ring(edit, 0), (Faces{0, 8, 9, 10, 6, 2}));
	// all round the middle one
	edit = whole;
	edit.Flip(1);
	const auto before = PictureOf(edit);
	EXPECT_TRUE(edit.DissolveFaces(Faces{0, 1, 2, 3, 5, 6, 7, 8}).empty());
	EXPECT_EQ(PictureOf(edit), before);
	edit = EditMesh::From(Cube());
	EXPECT_TRUE(edit.DissolveFaces(Faces{0, 1, 2, 3, 4, 5}).empty());
	ExpectGood(edit);
}

TEST(EditMesh, CollapsesEdges)
{
	auto mesh = Grid(3, 3);
	Dress(mesh);
	auto edit = EditMesh::From(mesh);
	EXPECT_TRUE(edit.CollapseEdge(edit.FindEdge(5, 6), 5));
	ExpectGood(edit);
	EXPECT_EQ(edit.FaceCount(), 9u);
	EXPECT_EQ(edit.FaceSize(1), 3u);
	EXPECT_EQ(edit.VertexEdgeCount(5), 6u);
	EXPECT_EQ(edit.Position(5), Vector3d(16, 16, 0));
	EXPECT_FALSE(edit.CollapseEdge(edit.FindEdge(0, 1), 5));
	EXPECT_FALSE(edit.CollapseEdge(9999, 5));
	auto fan = EditMesh::From(Fan(6));
	EXPECT_TRUE(fan.CollapseEdge(fan.FindEdge(1, 2), 1));
	ExpectGood(fan);
	EXPECT_EQ(fan.FaceCount(), 5u);
	EXPECT_EQ(fan.EdgeCount(), 10u);
	// down to nothing
	while (fan.EdgeCount())
	{
		const auto e = *fan.Edges().begin();
		fan.CollapseEdge(e, fan.EdgeVertex(e, 0));
		ExpectGood(fan);
	}
	EXPECT_EQ(fan.VertexCount(), 1u);
	EXPECT_EQ(fan.FaceCount(), 0u);
}

TEST(EditMesh, Welds)
{
	// two squares side by side with their own vertices
	auto two = EditMesh::From(Grid(1, 1));
	const auto copies = two.Duplicate({{}, {}, {0}});
	for (auto v : copies.to.vertices)
		two.SetPosition(v, two.Position(v) + Vector3d(16, 0, 0));
	two.Weld(std::vector<std::pair<Index, Index>>{{copies.to.vertices[0], 1}, {copies.to.vertices[2], 3}});
	ExpectGood(two);
	EXPECT_EQ(two.VertexCount(), 6u);
	EXPECT_EQ(two.EdgeCount(), 7u);
	EXPECT_TRUE(two.IsContinuous(two.FindEdge(1, 3)));
	// one face on another
	std::vector<std::pair<Index, Index>> pairs{{copies.to.vertices[1], 0}, {copies.to.vertices[3], 2}};
	two.Weld(pairs);
	ExpectGood(two);
	EXPECT_EQ(two.VertexCount(), 4u);
	EXPECT_EQ(two.FaceCount(), 1u);
	EXPECT_EQ(two.EdgeCount(), 4u);

	// opposite corners of a square, and of a six sided one
	auto square = EditMesh::From(Grid(1, 1));
	square.Weld(std::vector<std::pair<Index, Index>>{{0, 3}});
	ExpectGood(square);
	EXPECT_EQ(square.FaceCount(), 0u);
	EXPECT_EQ(square.EdgeCount(), 2u);
	auto six = EditMesh::From(Grid(2, 1));
	six.DissolveFaces(Faces{0, 1});
	six.Weld(std::vector<std::pair<Index, Index>>{{1, 4}});
	ExpectGood(six);
	EXPECT_EQ(six.FaceCount(), 2u);
	EXPECT_EQ(Ring(six, 0).size(), 3u);

	// chains, rings, to itself and what isn't there
	auto grid = EditMesh::From(Grid(3, 3));
	grid.Weld(std::vector<std::pair<Index, Index>>{{0, 1}, {1, 2}, {2, 0}, {5, 5}, {6, 99}, {99, 6}, {0, 7}});
	ExpectGood(grid);
	EXPECT_EQ(grid.VertexCount(), 14u);
	EXPECT_TRUE(grid.HasVertex(2));

	// all on one
	auto all = EditMesh::From(Grid(5, 5));
	std::vector<std::pair<Index, Index>> every;
	for (auto v : all.Vertices())
		every.push_back({v, 7});
	all.Weld(every);
	ExpectGood(all);
	EXPECT_EQ(all.VertexCount(), 1u);
	EXPECT_EQ(all.EdgeCount(), 0u);

	// a square with both sides keeps them
	auto sides = EditMesh::From(Make({{0, 0, 0}, {0, 8, 0}, {8, 8, 0}, {8, 0, 0}, {9, 0, 0}}, {{0, 1, 2, 3}, {3, 2, 1, 0}}));
	sides.Weld(std::vector<std::pair<Index, Index>>{{3, 4}});
	ExpectGood(sides);
	EXPECT_EQ(sides.FaceCount(), 2u);
}

TEST(EditMesh, Flips)
{
	auto mesh = Fin();
	Dress(mesh);
	auto edit = EditMesh::From(mesh);
	const auto before = PictureOf(edit);
	const auto normal = edit.FaceNormal(1);
	edit.Flip(1);
	ExpectGood(edit);
	ExpectUvsInPlace(edit);
	EXPECT_EQ(edit.FaceNormal(1), -normal);
	EXPECT_EQ(VerticesOf(edit, 1), (Faces{1, 5, 4, 0}));
	edit.Flip(1);
	EXPECT_EQ(PictureOf(edit), before);
	ExpectSame(EditMesh(edit).To(), mesh);
}

TEST(EditMesh, Duplicates)
{
	auto mesh = Grid(3, 3);
	Dress(mesh);
	auto edit = EditMesh::From(mesh);
	const auto [from, to] = edit.Duplicate({{15}, {edit.FindEdge(12, 13)}, {0, 1, 1, 88}});
	ExpectGood(edit);
	ExpectUvsInPlace(edit);
	EXPECT_EQ(from.faces, (Faces{0, 1}));
	EXPECT_EQ(from.vertices, (Faces{0, 1, 2, 4, 5, 6, 12, 13, 15}));
	EXPECT_EQ(from.edges.size(), 8u);
	ASSERT_EQ(to.vertices.size(), from.vertices.size());
	EXPECT_EQ(edit.VertexCount(), 25u);
	EXPECT_EQ(edit.EdgeCount(), 32u);
	EXPECT_EQ(edit.FaceCount(), 11u);
	EXPECT_EQ(edit.Material(to.faces[1]), edit.Material(1));
	EXPECT_EQ(edit.VertexEdge(to.vertices.back()), None);
	EXPECT_EQ(edit.VertexFaceCount(to.vertices[1]), 2u);
}

TEST(EditMesh, Detaches)
{
	auto mesh = Grid(3, 3);
	Dress(mesh);
	auto edit = EditMesh::From(mesh);
	auto split = edit.Detach(Faces{4});
	ExpectGood(edit);
	ExpectUvsInPlace(edit);
	EXPECT_EQ(split.size(), 4u);
	EXPECT_EQ(edit.VertexCount(), 20u);
	EXPECT_EQ(edit.EdgeCount(), 28u);
	for (auto e : edit.FaceEdges(4))
		EXPECT_TRUE(edit.IsBoundary(e));
	EXPECT_TRUE(edit.Detach(Faces{4}).empty());

	edit = EditMesh::From(mesh);
	split = edit.Detach(Faces{0, 1, 2, 0, 99});
	ExpectGood(edit);
	EXPECT_EQ(split.size(), 4u);
	EXPECT_TRUE(edit.IsManifold(edit.FindEdge(1, split[1].second)));

	edit = EditMesh::From(mesh);
	EXPECT_EQ(edit.DetachLoops(5, Sorted(edit.VertexLoops(5))), None);
	EXPECT_EQ(edit.DetachLoops(5, Faces{edit.FindLoop(8, 10)}), None);
	const auto v = edit.DetachLoops(5, Faces{edit.FindLoop(0, 5)});
	ExpectGood(edit);
	EXPECT_EQ(edit.VertexEdgeCount(v), 2u);
	EXPECT_EQ(edit.VertexEdgeCount(5), 4u);

	// along the middle, open at the side it reaches
	edit = EditMesh::From(mesh);
	split = edit.SplitEdges(Faces{edit.FindEdge(4, 5), edit.FindEdge(5, 6)});
	ExpectGood(edit);
	EXPECT_EQ(split.size(), 2u);
	EXPECT_EQ(edit.EdgeCount(), 26u);
	// one inside stays
	edit = EditMesh::From(mesh);
	EXPECT_TRUE(edit.SplitEdges(Faces{edit.FindEdge(5, 6)}).empty());
	ExpectGood(edit);
	auto fin = EditMesh::From(Fin());
	EXPECT_EQ(fin.SplitEdges(Faces{fin.FindEdge(0, 1)}).size(), 4u);
	ExpectGood(fin);
	std::vector<Index> parts;
	EXPECT_EQ(fin.Parts(parts), 3u);
	auto cube = EditMesh::From(Cube());
	cube.SplitEdges(Sorted(cube.Edges()));
	ExpectGood(cube);
	EXPECT_EQ(cube.Parts(parts), 6u);
	EXPECT_EQ(cube.EdgeCount(), 24u);
}

TEST(EditMesh, WeightsInFaces)
{
	std::vector<MeshData> meshes{Grid(1, 1), Fan(3), Cube()};
	meshes.push_back(Make({{0, 0, 0}, {0, 100, 0}, {100, 100, 0}, {100, 0, 0}, {60, 0, 0}, {60, 60, 0}, {40, 60, 0}, {40, 0, 0}}, {{0, 1, 2, 3, 4, 5, 6, 7}}));
	std::mt19937_64 engine(3);
	std::vector<EditMesh::Weighted> weights;
	for (const auto& mesh : meshes)
	{
		const auto edit = EditMesh::From(mesh);
		for (auto f : edit.Faces())
		{
			// where the weights put it is where it is
			auto expect = [&](const Vector3d& point) {
				edit.Weights(f, point, weights);
				ASSERT_EQ(weights.size(), edit.FaceSize(f));
				Vector3d sum;
				double all = 0.0;
				for (const auto& [l, weight] : weights)
				{
					sum += edit.Position(edit.LoopVertex(l)) * weight;
					all += weight;
				}
				EXPECT_NEAR(all, 1.0, 1e-9);
				EXPECT_NEAR(gmx::math::Distance(sum, point), 0.0, 1e-6);
			};
			std::vector<Index> triangles;
			edit.Triangulate(f, triangles);
			std::uniform_real_distribution<double> unit;
			for (int i = 0; i < 200; ++i)
			{
				const auto t = engine() % (triangles.size() / 3) * 3;
				const double a = unit(engine), b = unit(engine) * (1 - a);
				auto at = [&](std::size_t k) { return edit.Position(edit.LoopVertex(triangles[t + k])); };
				expect(at(0) * a + at(1) * b + at(2) * (1 - a - b));
			}
			for (auto l : edit.FaceLoops(f))
			{
				const auto a = edit.Position(edit.LoopVertex(l)), b = edit.Position(edit.LoopVertex(edit.NextLoop(l)));
				expect(a);
				expect(a + (b - a) * 0.3);
				expect(a + (b - a) * 1e-9);
			}
		}
	}
	// no area
	auto line = EditMesh::From(Make({{0, 0, 0}, {10, 0, 0}, {20, 0, 0}}, {{0, 1, 2}}));
	line.Weights(0, {5, 3, 0}, weights);
	EXPECT_NEAR(weights[0].weight + weights[1].weight, 1.0, 1e-12);
	EXPECT_NEAR(weights[0].weight, 0.5, 1e-12);
	line.SetPosition(1, {});
	line.SetPosition(2, {});
	line.Weights(0, {5, 3, 0}, weights);
	EXPECT_NEAR(weights[0].weight, 1.0, 1e-12);

	auto mesh = Grid(1, 1);
	Dress(mesh);
	auto edit = EditMesh::From(mesh);
	EXPECT_NEAR(edit.UvAt(0, {4, 12, 50}).u, 4.0, 1e-5);
	EXPECT_NEAR(edit.UvAt(0, {4, 12, 50}).v, 12.0, 1e-5);
	const auto v = edit.AddVertex({16, 8, 0});
	edit.MixVertexIn(v, 0);
	EXPECT_NEAR(edit.Weight(0, v), (edit.Weight(0, 1) + edit.Weight(0, 3)) / 2, 1e-6);
}

TEST(EditMesh, SelectionModes)
{
	auto edit = EditMesh::From(Grid(3, 3));
	using Mode = EditMesh::SelectMode;
	auto counts = [&] {
		return std::array{std::ranges::count_if(Sorted(edit.Vertices()), [&](Index v) { return edit.VertexSelected(v); }),
			std::ranges::count_if(Sorted(edit.Edges()), [&](Index e) { return edit.EdgeSelected(e); }),
			std::ranges::count_if(Sorted(edit.Faces()), [&](Index f) { return edit.FaceSelected(f); })};
	};
	for (auto v : {0, 1, 4, 5, 10})
		edit.SelectVertex(v, true);
	edit.FlushSelection(Mode::Vertices);
	EXPECT_EQ(counts(), (std::array<std::ptrdiff_t, 3>{5, 4, 1}));
	edit.FlushSelection(Mode::Edges);
	EXPECT_EQ(counts(), (std::array<std::ptrdiff_t, 3>{4, 4, 1}));
	edit.SelectFace(8, true);
	edit.FlushSelection(Mode::Faces);
	EXPECT_EQ(counts(), (std::array<std::ptrdiff_t, 3>{8, 8, 2}));
	edit.SelectNone();
	EXPECT_EQ(counts(), (std::array<std::ptrdiff_t, 3>{0, 0, 0}));
	EXPECT_EQ(edit.Check(), "");
}

TEST(EditMesh, ManyRandomChanges)
{
	std::vector<MeshData> starts{Cube(), Grid(4, 4), Fan(12), Fin(), Grid(1, 9), MeshData()};
	std::array<std::size_t, 24> worked{};
	for (std::size_t m = 0; m < starts.size() * 60; ++m)
	{
		auto mesh = starts[m % starts.size()];
		if (m % 2)
			Dress(mesh);
		std::mt19937_64 engine(m + 1);
		auto edit = EditMesh::From(mesh);
		auto roll = [&](std::size_t count) { return static_cast<Index>(engine() % std::max<std::size_t>(count, 1)); };
		// mostly ones that are there
		auto vertex = [&] {
			for (int i = 0; i < 20; ++i)
			{
				if (const auto v = roll(edit.VertexEnd()); edit.HasVertex(v))
					return v;
			}
			return roll(edit.VertexEnd() + 3);
		};
		auto edge = [&] {
			for (int i = 0; i < 20; ++i)
			{
				if (const auto e = roll(edit.EdgeEnd()); edit.HasEdge(e))
					return e;
			}
			return roll(edit.EdgeEnd() + 3);
		};
		auto face = [&] {
			for (int i = 0; i < 20; ++i)
			{
				if (const auto f = roll(edit.FaceEnd()); edit.HasFace(f))
					return f;
			}
			return roll(edit.FaceEnd() + 3);
		};
		auto some = [&](auto&& one, std::size_t most) {
			std::vector<Index> all(roll(most) + 1);
			for (auto& i : all)
				i = one();
			return all;
		};
		auto place = [&] { return Vector3d(roll(64), roll(64), roll(64)); };
		for (int change = 0; change < 400; ++change)
		{
			// kept from dying out and from growing on
			if (edit.VertexCount() < 6 || edit.FaceCount() < 2)
			{
				std::vector<Index> corners;
				for (int i = 0; i < 6; ++i)
					corners.push_back(edit.AddVertex(place()));
				edit.AddFace(corners);
				edit.AddFace(Faces{corners[2], corners[0], corners[1]});
			}
			if (edit.VertexCount() > 120)
			{
				std::vector<Index> gone;
				for (auto v : edit.Vertices())
				{
					if (roll(3))
						gone.push_back(v);
				}
				edit.Remove({gone, {}, {}}, EditMesh::Removal::Vertices);
			}
			if (roll(4) == 0)
				edit.SelectVertex(*edit.Vertices().begin(), roll(2));
			const auto kind = roll(24);
			const bool watched = roll(4) == 0;
			const auto before = watched ? PictureOf(edit) : Picture();
			bool did = true;
			switch (kind)
			{
			case 0:
				edit.AddVertex(place(), vertex());
				break;
			case 1:
				did = edit.AddEdge(vertex(), vertex(), edge()) != None;
				break;
			case 2:
				did = edit.AddFace(some(vertex, 6), face()) != None;
				break;
			case 3:
				edit.RemoveFace(face());
				break;
			case 4:
				edit.RemoveEdge(edge());
				break;
			case 5:
				edit.RemoveVertex(vertex());
				break;
			case 6:
				edit.Remove({some(vertex, 3), some(edge, 3), some(face, 3)}, static_cast<EditMesh::Removal>(roll(5)));
				break;
			case 7:
			case 8:
			{
				const auto e = edge();
				did = edit.SplitEdge(e, edit.HasEdge(e) && roll(20) ? edit.EdgeVertex(e, roll(2)) : vertex(), roll(11) / 10.0).vertex != None;
				break;
			}
			case 9:
			case 10:
			{
				const auto f = face();
				if (!edit.HasFace(f))
					break;
				std::vector<Index> loops;
				for (auto l : edit.FaceLoops(f))
					loops.push_back(l);
				const auto size = loops.size();
				std::vector<Index> between;
				for (auto i = roll(3); i > 0; --i)
					between.push_back(edit.AddVertex(edit.FaceCentre(f)));
				const auto a = loops[roll(size)], b = loops[roll(size)];
				worked[kind] += edit.SplitFace(a, b, between).face != None;
				break;
			}
			case 11:
				did = edit.JoinFaces(edge()) != None;
				break;
			case 12:
				did = edit.JoinEdges(vertex()) != None;
				break;
			case 13:
				did = edit.DissolveVertex(vertex());
				break;
			case 14:
				did = edit.DissolveEdge(edge(), roll(2));
				break;
			case 15:
				did = !edit.DissolveFaces(some(face, 6), roll(2)).empty();
				break;
			case 16:
			{
				const auto e = edge();
				did = edit.CollapseEdge(e, edit.HasEdge(e) ? edit.EdgeVertex(e, roll(2)) : vertex());
				break;
			}
			case 17:
			{
				std::vector<std::pair<Index, Index>> pairs(roll(5) + 1);
				for (auto& pair : pairs)
					pair = {vertex(), vertex()};
				edit.Weld(pairs);
				break;
			}
			case 18:
				edit.Flip(face());
				break;
			case 19:
				edit.Duplicate({some(vertex, 3), some(edge, 3), some(face, 3)});
				break;
			case 20:
				did = !edit.Detach(some(face, 4)).empty();
				break;
			case 21:
			{
				const auto v = vertex();
				if (!edit.HasVertex(v))
					break;
				auto loops = Sorted(edit.VertexLoops(v));
				loops.resize(roll(loops.size() + 1));
				did = edit.DetachLoops(v, loops) != None;
				break;
			}
			case 22:
				did = !edit.SplitEdges(some(edge, 5)).empty();
				break;
			case 23:
			{
				// some points in it joined up
				const auto f = face();
				if (!edit.HasFace(f))
					break;
				std::vector<Index> ends = VerticesOf(edit, f), edges;
				for (int i = 0; i < 4; ++i)
				{
					const auto a = edit.Position(ends[roll(ends.size())]);
					ends.push_back(edit.AddVertex(edit.FaceCentre(f) * 0.6 + a * 0.4 + place() * 0.02));
				}
				for (int i = 0; i < 7; ++i)
				{
					if (const auto e = edit.AddEdge(ends[roll(ends.size())], ends[roll(ends.size())]); e != None)
						edges.push_back(e);
				}
				worked[kind] += !edit.CutFace(f, edges).empty();
				break;
			}
			}
			if (kind != 9 && kind != 10 && kind != 23)
				worked[kind] += did;
			ASSERT_EQ(edit.Check(), "") << "mesh " << m << " change " << change << " kind " << kind;
			if (watched && !did)
			{
				ASSERT_EQ(PictureOf(edit), before) << "mesh " << m << " change " << change << " kind " << kind;
			}
			if (change % 40 == 0)
				ExpectGood(edit);
			if (HasFatalFailure())
				FAIL() << "mesh " << m << " change " << change << " kind " << kind;
			if (change % 150 == 149)
			{
				edit.Compact();
				ASSERT_EQ(edit.Check(), "");
			}
		}
	}
	for (std::size_t kind = 0; kind < worked.size(); ++kind)
		EXPECT_GT(worked[kind], 100u) << "kind " << kind;
}

TEST(EditMesh, RandomCutsKeepTheAreaAndTheUvs)
{
	for (std::uint64_t seed = 1; seed <= 60; ++seed)
	{
		std::mt19937_64 engine(seed);
		auto mesh = Grid(6, 6);
		Dress(mesh);
		auto edit = EditMesh::From(mesh);
		auto one = [&](auto&& range) {
			const auto all = Sorted(range);
			return all[engine() % all.size()];
		};
		std::size_t cuts = 0;
		double area = 96.0 * 96.0;
		for (int change = 0; change < 150; ++change)
		{
			switch (engine() % 7)
			{
			case 0:
			{
				const auto e = one(edit.Edges());
				edit.SplitEdge(e, edit.EdgeVertex(e, engine() % 2), engine() % 101 / 100.0);
				break;
			}
			case 1:
			case 2:
			{
				const auto f = one(edit.Faces());
				edit.SplitFace(one(edit.FaceLoops(f)), one(edit.FaceLoops(f)));
				break;
			}
			case 3:
			{
				// a square in the middle, joined to a corner at times
				const auto f = one(edit.Faces());
				const auto middle = edit.FaceCentre(f);
				std::vector<Index> corners, edges;
				for (auto [x, y] : {std::pair{-0.4, -0.3}, {0.4, -0.35}, {0.3, 0.4}, {-0.35, 0.3}})
					corners.push_back(edit.AddVertex(middle + Vector3d(x, y, 0)));
				for (int i = 0; i < 4; ++i)
					edges.push_back(edit.AddEdge(corners[i], corners[(i + 1) % 4]));
				if (engine() % 2)
					edges.push_back(edit.AddEdge(corners[0], one(edit.FaceVertices(f))));
				if (edit.CutFace(f, edges).empty())
					edit.Remove({corners, {}, {}}, EditMesh::Removal::Vertices);
				else
					++cuts;
				break;
			}
			case 4:
			{
				const auto count = edit.FaceCount();
				edit.JoinFaces(one(edit.Edges()));
				// folded onto one that was there
				if (edit.FaceCount() + 2 == count)
					area = AreaUp(edit);
				break;
			}
			case 5:
				if (const auto v = one(edit.Vertices()); !edit.IsVertexBoundary(v) && edit.VertexEdgeCount(v) > 2)
					edit.DissolveVertex(v);
				break;
			case 6:
				edit.DissolveFaces(Faces{one(edit.Faces()), one(edit.Faces()), one(edit.Faces())});
				break;
			}
			ASSERT_EQ(edit.Check(), "") << "seed " << seed << " change " << change;
			ASSERT_NEAR(AreaUp(edit), area, 1e-6) << "seed " << seed << " change " << change;
		}
		EXPECT_GT(cuts, 0u);
		ExpectUvsInPlace(edit);
	}
}

namespace
{
	/// The middle of a few runs, in milliseconds each
	template <class Fn>
	void Time(const char* what, int runs, Fn&& fn)
	{
		std::vector<double> times;
		for (int i = 0; i < runs; ++i)
		{
			const auto start = std::chrono::steady_clock::now();
			fn(i);
			times.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
		}
		std::ranges::sort(times);
		std::printf("%-44s %9.4f ms, at most %9.4f\n", what, times[times.size() / 2], times.back());
	}
}

// Times on a million vertices. Run it with --gtest_also_run_disabled_tests
TEST(EditorSpeed, DISABLED_EditMesh)
{
	auto mesh = Grid(1000, 1000);
	Dress(mesh);
	std::printf("%u vertices, %u faces\n", mesh.VertexCount(), mesh.FaceCount());
	EditMesh edit;
	Time("from a mesh", 9, [&](int) { edit = EditMesh::From(mesh); });
	Time("from a mesh on one thread", 3, [&](int) { edit = EditMesh::From(mesh, Threads::One); });
	Time("to a mesh, nothing changed", 9, [&](int) { EXPECT_EQ(edit.To().FaceCount(), 1000000u); });
	EditMesh copy;
	Time("a copy", 9, [&](int) { copy = edit; });
	Time("checked", 3, [&](int) { EXPECT_EQ(edit.Check(), ""); });
	Time("every vertex moved", 9, [&](int) {
		for (auto v : edit.Vertices())
			edit.SetPosition(v, edit.Position(v) + Vector3d(0, 0, 1));
	});
	EditMesh::Maps maps;
	edit.RemoveVertex(5000);
	Time("to a mesh, a vertex removed", 9, [&](int i) {
		edit.RemoveFace(500000 + i);
		edit.To(&maps);
	});
	Time("the same with the corners kept", 9, [&](int i) {
		edit.RemoveFace(600000 + i);
		edit.To(&maps, EditMesh::Corners::Kept);
	});
	Time("the same on one thread", 3, [&](int i) {
		edit.RemoveFace(700000 + i);
		edit.To(&maps, EditMesh::Corners::InOrder, Threads::One);
	});
	double sum = 0.0;
	Time("every vertex's normal", 3, [&](int) {
		for (auto v : edit.Vertices())
			sum += edit.VertexNormal(v).z;
	});
	std::size_t found = 0;
	Time("an edge ring", 9, [&](int i) { found += edit.WalkEdgeRing(edit.FindEdge(300000 + i * 1001, 300001 + i * 1001)).size(); });
	Time("an edge loop", 9, [&](int i) { found += edit.WalkEdgeLoop(edit.FindEdge(300000 + i * 1001, 300001 + i * 1001)).size(); });
	Time("linked parts", 3, [&](int) {
		std::vector<Index> parts;
		found += edit.Parts(parts);
	});
	Time("100,000 edges split", 3, [&](int i) {
		for (Index e = 0; e < 100000; ++e)
			edit.SplitEdge(e + i * 100000, edit.EdgeVertex(e + i * 100000, 0), 0.5);
	});
	Time("10,000 edges collapsed", 3, [&](int i) {
		for (Index e = 0; e < 10000; ++e)
		{
			const auto at = 1000000 + i * 100000 + e * 7;
			if (edit.HasEdge(at))
				edit.CollapseEdge(at, edit.EdgeVertex(at, 0));
		}
	});
	std::vector<Index> half;
	for (auto f : copy.Faces())
	{
		if (f % 1000 < 500)
			half.push_back(f);
	}
	auto twice = copy;
	Time("half of the faces duplicated", 1, [&](int) { found += twice.Duplicate({{}, {}, half}).to.faces.size(); });
	Time("half of the faces detached", 1, [&](int) { found += copy.Detach(half).size(); });
	Time("they and the rest welded again", 1, [&](int) {
		std::vector<std::pair<Index, Index>> pairs;
		for (Index i = 1002001; i < copy.VertexEnd(); ++i)
			pairs.push_back({i, 500 + (i - 1002001) * 1001});
		copy.Weld(pairs);
	});
	EXPECT_EQ(copy.VertexCount(), mesh.VertexCount());
	Time("numbered again", 3, [&](int i) {
		edit.RemoveFace(800000 + i);
		edit.Compact();
	});
	EXPECT_EQ(edit.Check(), "");
	EXPECT_EQ(copy.Check(), "");
	std::printf("%zu found, %.0f\n", found, sum);
}
