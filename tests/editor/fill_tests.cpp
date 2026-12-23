#include "mesh_makers.h"

#include "editor/mesh_fill.h"

#include <gtest/gtest.h>

using namespace gmx::editor;
using namespace gmx::editor::makers;

namespace
{
	const Vector3d Up{0, 0, 1};

	void SelectRound(EditMesh& mesh, auto&& which)
	{
		mesh.SelectNone();
		for (const auto v : mesh.Vertices())
			mesh.SelectVertex(v, which(mesh.Position(v)));
		mesh.FlushSelection(EditMesh::SelectMode::Vertices);
	}

	double AreaOf(const EditMesh& mesh)
	{
		double sum = 0.0;
		for (const auto f : mesh.Faces())
			sum += mesh.FaceArea(f);
		return sum;
	}

	/// A ring of edges and nothing else
	void AddRing(EditMesh& mesh, int count, double size, const Vector3d& at)
	{
		const auto first = mesh.VertexEnd();
		for (int i = 0; i < count; ++i)
		{
			const double angle = i * 2.0 * std::numbers::pi / count;
			mesh.SelectVertex(mesh.AddVertex(at + Vector3d(std::cos(angle) * size, std::sin(angle) * size, 0.0)), true);
		}
		for (int i = 0; i < count; ++i)
			mesh.SelectEdge(mesh.AddEdge(first + static_cast<Index>(i), first + static_cast<Index>((i + 1) % count)), true);
	}
}

TEST(MeshFill, ClosesAHole)
{
	auto mesh = Cube();
	for (const auto f : mesh.Faces())
		PutWorldTexture(mesh, f);
	mesh.RemoveFace(1);
	SelectRound(mesh, [](const Vector3d& at) { return at.z == 64.0; });
	ASSERT_TRUE(MakeEdgeFace(mesh, -Up));
	EXPECT_EQ(mesh.Check(), "");
	EXPECT_EQ(Open(mesh), "");
	EXPECT_NEAR(Volume(mesh), 64.0 * 64.0 * 64.0, 1.0e-6);
	EXPECT_EQ(SelectedFaces(mesh).size(), 1u);
	EXPECT_FALSE(MakeEdgeFace(mesh, Up));
}

TEST(MeshFill, MakesEdgesAndFaces)
{
	hammermesh::MeshData data;
	auto mesh = EditMesh::From(data);
	for (const auto& at : {Vector3d(0, 0, 0), Vector3d(16, 0, 0), Vector3d(16, 16, 0), Vector3d(0, 16, 0)})
		mesh.SelectVertex(mesh.AddVertex(at), true);
	auto cloud = mesh;
	ASSERT_TRUE(MakeEdgeFace(cloud, Up));
	EXPECT_NEAR(AreaOf(cloud), 256.0, 1.0e-9);
	EXPECT_GT(cloud.FaceNormal(0).z, 0.0);

	mesh.SelectVertex(2, false);
	mesh.SelectVertex(3, false);
	ASSERT_TRUE(MakeEdgeFace(mesh, Up));
	EXPECT_EQ(mesh.EdgeCount(), 1u);
	// two edges across from each other
	mesh.SelectEdge(mesh.AddEdge(2, 3), true);
	mesh.FlushSelection(EditMesh::SelectMode::Edges);
	ASSERT_TRUE(MakeEdgeFace(mesh, -Up));
	EXPECT_NEAR(AreaOf(mesh), 256.0, 1.0e-9);
	EXPECT_LT(mesh.FaceNormal(0).z, 0.0);
	EXPECT_EQ(mesh.Check(), "");
}

TEST(MeshFill, GoesOnAlongAHole)
{
	// a row out of the middle of a grid
	auto mesh = Grid(3, 5);
	for (const Index y : {1, 2, 3})
		mesh.RemoveFace(1 + y * 3);
	const auto first = mesh.FindEdge(1 + 4, 2 + 4);
	mesh.SelectNone();
	mesh.SelectEdge(first, true);
	mesh.FlushSelection(EditMesh::SelectMode::Edges);
	for (int i = 0; i < 3; ++i)
	{
		ASSERT_TRUE(MakeEdgeFace(mesh, Up)) << i;
		EXPECT_EQ(mesh.Check(), "");
	}
	EXPECT_NEAR(AreaOf(mesh), 48.0 * 80.0, 1.0e-9);
	for (const auto f : mesh.Faces())
		EXPECT_GT(mesh.FaceNormal(f).z, 0.0);
	EXPECT_EQ(mesh.FaceCount(), 15u);
}

TEST(MeshFill, JoinsFaces)
{
	auto mesh = Grid(3, 1);
	SelectFaces(mesh, std::vector<Index>{0, 1});
	ASSERT_TRUE(MakeEdgeFace(mesh, Up));
	EXPECT_EQ(mesh.FaceCount(), 2u);
	EXPECT_NEAR(AreaOf(mesh), 768.0, 1.0e-9);
}

TEST(MeshFill, LeavesHolesOut)
{
	hammermesh::MeshData data;
	for (const bool beauty : {false, true})
	{
		auto mesh = EditMesh::From(data);
		AddRing(mesh, 24, 100.0, {});
		AddRing(mesh, 8, 20.0, {40, 0, 0});
		AddRing(mesh, 12, 25.0, {-40, 10, 0});
		AddRing(mesh, 5, 8.0, {-40, 10, 0});
		auto ring = [](int count, double size) { return count * 0.5 * size * size * std::sin(2.0 * std::numbers::pi / count); };
		const double area = ring(24, 100.0) - ring(8, 20.0) - ring(12, 25.0) + ring(5, 8.0);
		ASSERT_TRUE(FillEdges(mesh, beauty, Up));
		EXPECT_EQ(mesh.Check(), "");
		EXPECT_NEAR(AreaOf(mesh), area, 1.0e-6);
		// by the edges: a triangle for each, two more for each hole
		EXPECT_EQ(mesh.FaceCount(), 24u + 8u + 12u + 2u + 3u);
		for (const auto f : mesh.Faces())
			EXPECT_GT(mesh.FaceNormal(f).z, 0.99);
	}
}

TEST(MeshFill, FillsAnyPolygon)
{
	hammermesh::MeshData data;
	for (int seed = 0; seed < 300; ++seed)
	{
		Random random(static_cast<unsigned>(seed));
		auto mesh = EditMesh::From(data);
		const int count = Whole(random, 3, 60);
		double area = 0.0;
		std::vector<Vector3d> points;
		for (int i = 0; i < count; ++i)
		{
			const double angle = i * 2.0 * std::numbers::pi / count, far = Between(random, 30.0, 100.0);
			points.push_back({std::cos(angle) * far, std::sin(angle) * far, 0.0});
			mesh.SelectVertex(mesh.AddVertex(points.back()), true);
		}
		for (int i = 0; i < count; ++i)
		{
			const auto &a = points[static_cast<std::size_t>(i)], &b = points[static_cast<std::size_t>((i + 1) % count)];
			area += (a.x * b.y - a.y * b.x) * 0.5;
			mesh.SelectEdge(mesh.AddEdge(static_cast<Index>(i), static_cast<Index>((i + 1) % count)), true);
		}
		// a small one in the middle
		if (seed % 2 && count > 5)
		{
			AddRing(mesh, 6, 9.0, {});
			area -= 3.0 * 81.0 * std::sin(std::numbers::pi / 3.0);
		}
		ASSERT_TRUE(FillEdges(mesh, seed % 3 != 0, Up)) << seed;
		ASSERT_EQ(mesh.Check(), "") << seed;
		ASSERT_NEAR(AreaOf(mesh), area, 1.0e-6) << seed;
	}
}

TEST(MeshFill, GridsFindTheirCorners)
{
	auto mesh = Grid(9, 6);
	std::vector<Index> gone;
	for (Index y = 1; y < 5; ++y)
	{
		for (Index x = 2; x < 7; ++x)
			gone.push_back(x + y * 9);
	}
	mesh.Remove({{}, {}, gone}, EditMesh::Removal::Faces);
	SelectRound(mesh, [](const Vector3d& at) { return at.x >= 32.0 && at.x <= 112.0 && at.y >= 16.0 && at.y <= 80.0; });
	const auto shape = GridFor(mesh);
	EXPECT_TRUE(shape.span == 5 || shape.span == 4);
	ASSERT_TRUE(FillGrid(mesh, shape, -Up));
	EXPECT_EQ(mesh.Check(), "");
	EXPECT_EQ(mesh.FaceCount(), 54u);
	EXPECT_NEAR(AreaOf(mesh), 54.0 * 256.0, 1.0e-6);
	for (const auto f : mesh.Faces())
	{
		EXPECT_GT(mesh.FaceNormal(f).z, 0.99);
		EXPECT_NEAR(mesh.FaceArea(f), 256.0, 1.0e-6);
	}
}

TEST(MeshFill, BridgesTwoFaces)
{
	for (const int cuts : {0, 3})
	{
		auto mesh = Cube();
		{
			// another one above it, turned round
			std::vector<Index> vertices;
			for (int i = 0; i < 8; ++i)
				vertices.push_back(mesh.AddVertex(Vector3d(64 - (i & 1) * 64.0, 64 - (i >> 1 & 1) * 64.0, 128 + (i >> 2) * 64.0)));
			for (const auto& face : std::vector<std::vector<Index>>{{0, 1, 3, 2}, {4, 6, 7, 5}, {0, 4, 5, 1}, {2, 3, 7, 6}, {0, 2, 6, 4}, {1, 5, 7, 3}})
			{
				std::vector<Index> corners;
				for (const auto i : face)
					corners.push_back(vertices[i]);
				mesh.AddFace(corners);
			}
		}
		for (const auto f : mesh.Faces())
			PutWorldTexture(mesh, f);
		std::vector<Index> facing;
		for (const auto f : mesh.Faces())
		{
			const double z = mesh.FaceCentre(f).z;
			if (z == 64.0 || z == 128.0)
				facing.push_back(f);
		}
		ASSERT_EQ(facing.size(), 2u);
		SelectFaces(mesh, facing);
		ASSERT_TRUE(Bridge(mesh, {BridgeShape::Connect::Open, 0, cuts, 1.0, false, 0.5}));
		EXPECT_EQ(mesh.Check(), "");
		EXPECT_EQ(Open(mesh), "");
		EXPECT_NEAR(Volume(mesh), 64.0 * 64.0 * 192.0, 1.0e-6);
		EXPECT_EQ(mesh.FaceCount(), 10u + 4u * static_cast<Index>(cuts + 1));
	}
}

TEST(MeshFill, BridgesStayClosed)
{
	for (int seed = 0; seed < 600; ++seed)
	{
		Random random(static_cast<unsigned>(seed));
		auto mesh = Solid(random, seed);
		makers::Dress(mesh, random);
		// two faces that don't touch
		std::vector<Index> all;
		for (const auto f : mesh.Faces())
			all.push_back(f);
		auto any = [&] { return all[static_cast<std::size_t>(Whole(random, 0, static_cast<int>(all.size()) - 1))]; };
		const auto a = any(), b = any();
		bool apart = a != b;
		for (const auto v : mesh.FaceVertices(a))
			apart = apart && mesh.FindLoop(b, v) == EditMesh::None;
		if (!apart)
			continue;
		SelectFaces(mesh, std::vector{a, b});
		ASSERT_TRUE(Bridge(mesh, {BridgeShape::Connect::Open, Whole(random, -2, 2), Whole(random, 0, 3), Between(random, 0.0, 2.0), false, 0.5})) << seed;
		ASSERT_EQ(mesh.Check(), "") << seed;
		ASSERT_EQ(Open(mesh), "") << seed;
		ASSERT_EQ(Finite(mesh), "") << seed;
	}
}

TEST(MeshFill, MergesLoops)
{
	auto mesh = Grid(1, 1);
	mesh.RemoveFace(0);
	hammermesh::MeshData data;
	auto rings = EditMesh::From(data);
	AddRing(rings, 8, 32.0, {});
	AddRing(rings, 8, 32.0, {0, 0, 16});
	ASSERT_TRUE(Bridge(rings, {BridgeShape::Connect::Open, 0, 0, 1.0, true, 0.25}));
	EXPECT_EQ(rings.Check(), "");
	EXPECT_EQ(rings.VertexCount(), 8u);
	for (const auto v : rings.Vertices())
		EXPECT_TRUE(rings.Position(v).z == 4.0 || rings.Position(v).z == 12.0);
	EXPECT_FALSE(Bridge(rings, {}));
}

TEST(MeshFill, AnythingSelectedKeepsAMeshWhole)
{
	for (int seed = 0; seed < 1500; ++seed)
	{
		Random random(static_cast<unsigned>(seed) + 40000);
		auto mesh = seed % 3 ? Solid(random, seed) : Grid(Whole(random, 1, 5), Whole(random, 1, 5));
		makers::Dress(mesh, random);
		for (int i = Whole(random, 0, 6); i > 0; --i)
		{
			const auto f = static_cast<Index>(Whole(random, 0, static_cast<int>(mesh.FaceEnd()) - 1));
			if (mesh.HasFace(f))
				mesh.RemoveFace(f);
		}
		mesh.SelectNone();
		const int oneIn = Whole(random, 1, 6);
		const bool edges = Whole(random, 0, 1);
		if (edges)
		{
			for (const auto e : mesh.Edges())
				mesh.SelectEdge(e, Whole(random, 0, 1) ? mesh.EdgeFaceCount(e) < 2 : Whole(random, 1, oneIn) == 1);
		}
		else
		{
			for (const auto v : mesh.Vertices())
				mesh.SelectVertex(v, Whole(random, 1, oneIn) == 1);
		}
		mesh.FlushSelection(edges ? EditMesh::SelectMode::Edges : EditMesh::SelectMode::Vertices);
		const int what = Whole(random, 0, 3);
		if (what == 0)
			MakeEdgeFace(mesh, Up);
		else if (what == 1)
			FillEdges(mesh, Whole(random, 0, 1) == 1, Up);
		else if (what == 2)
		{
			auto shape = GridFor(mesh);
			if (Whole(random, 0, 1))
				shape = {Whole(random, -3, 9), Whole(random, -9, 9)};
			FillGrid(mesh, shape, Up);
		}
		else
			Bridge(mesh, {static_cast<BridgeShape::Connect>(Whole(random, 0, 2)), Whole(random, -3, 3), Whole(random, 0, 2), 1.0, Whole(random, 0, 3) == 0, 0.5});
		ASSERT_EQ(mesh.Check(), "") << seed << " " << what;
		ASSERT_EQ(Finite(mesh), "") << seed << " " << what;
	}
}
