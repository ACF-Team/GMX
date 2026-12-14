#include "gmx/world/mesh_trace.h"
#include "gmx/world/triangle_mesh.h"

#include "gmxbsplib.h"

#include <gtest/gtest.h>

#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <set>
#include <tuple>

using namespace gmx;
using namespace gmx::world;

namespace
{
	/// A square from (0, 0) to (size, size) at height z, facing up
	TriangleMesh Square(double size, double z)
	{
		TriangleMesh mesh;
		auto material = mesh.Material("gm_construct/flatgrass");
		for (auto [x, y] : {std::pair{0.0, 0.0}, std::pair{size, 0.0}, std::pair{size, size}, std::pair{0.0, size}})
			mesh.vertices.push_back({{x, y, z}, {x, y}});
		mesh.triangles.push_back({{0, 2, 1}, material});
		mesh.triangles.push_back({{0, 3, 2}, material});
		return mesh;
	}

	/// Hills over (0, 0) to (8192, 8192): a grid of 128 unit cells around height 4096
	TriangleMesh Hills()
	{
		TriangleMesh mesh;
		auto material = mesh.Material("gm_construct/flatgrass");
		const int cells = 64;
		const double size = 128.0;
		for (int y = 0; y <= cells; ++y)
		{
			for (int x = 0; x <= cells; ++x)
			{
				const double px = x * size, py = y * size;
				const double pz = 4096.0 + 600.0 * std::sin(px / 900.0) * std::cos(py / 1300.0) + 200.0 * std::sin((px + py) / 350.0);
				mesh.vertices.push_back({{px, py, pz}, {px, py}});
			}
		}
		auto at = [&](int x, int y) { return static_cast<std::uint32_t>(y * (cells + 1) + x); };
		for (int y = 0; y < cells; ++y)
		{
			for (int x = 0; x < cells; ++x)
			{
				mesh.triangles.push_back({{at(x, y), at(x + 1, y + 1), at(x + 1, y)}, material});
				mesh.triangles.push_back({{at(x, y), at(x, y + 1), at(x + 1, y + 1)}, material});
			}
		}
		return mesh;
	}
}

TEST(TriangleMesh, LumpRoundTrip)
{
	auto mesh = Square(100.0, 5.0);
	mesh.vertices[1].position.x = 8589934592.25;
	mesh.vertices[3].blend = {10, 20, 30, 40};
	auto lump = MeshLumpOf(mesh);
	auto back = MeshFromLump(lump);
	ASSERT_TRUE(back) << back.error();
	ASSERT_EQ(back->vertices.size(), 4u);
	EXPECT_EQ(back->vertices[1].position.x, 8589934592.25);
	EXPECT_EQ(back->vertices[2].texture[1], 100.0);
	EXPECT_EQ(back->vertices[3].blend, (std::array<std::uint8_t, 4>{10, 20, 30, 40}));
	EXPECT_EQ(back->vertices[0].blend, (std::array<std::uint8_t, 4>{255, 0, 0, 0}));
	ASSERT_EQ(back->triangles.size(), 2u);
	EXPECT_EQ(back->triangles[0].vertices[1], 2u);
	EXPECT_EQ(back->materials, std::vector<std::string>{"gm_construct/flatgrass"});

	lump.resize(lump.size() - 3);
	EXPECT_FALSE(MeshFromLump(lump));
}

TEST(TriangleMesh, SkirtsHangFromOpenEdgesOnly)
{
	auto mesh = Square(10.0, 0.0);
	// the diagonal is shared
	EXPECT_EQ(OpenEdges(mesh).size(), 4u);
	auto skirted = WithSkirts(mesh, 50.0);
	EXPECT_EQ(skirted.triangles.size(), 2u + 4u * 4u);
	EXPECT_EQ(skirted.vertices.size(), 4u + 4u * 2u);
	EXPECT_EQ(BoundsOf(skirted)->min.z, -50.0);
	// on a grid only the edges along its lines: x = 0 and y = 0 on one 1000 apart
	EXPECT_EQ(BorderEdges(mesh, 10.0).size(), 4u);
	EXPECT_EQ(BorderEdges(mesh, 1000.0).size(), 2u);
}

TEST(TriangleMesh, FrontIsClockwiseFromAbove)
{
	auto mesh = Square(10.0, 0.0);
	auto normal = TriangleNormal(mesh, mesh.triangles[0]);
	EXPECT_NEAR(normal.z, 1.0, 1e-12);
	for (const auto& n : VertexNormals(mesh))
		EXPECT_NEAR(n.z, 1.0, 1e-12);
}

TEST(MeshTrace, BoxLandsOnTheSquare)
{
	MeshTraceTree tree(std::make_shared<const TriangleMesh>(Square(1000.0, 0.0)));
	math::Vector3d extents{16.0, 16.0, 36.0};
	auto hit = tree.Sweep({500.0, 500.0, 100.0}, {0.0, 0.0, -200.0}, extents);
	ASSERT_TRUE(hit);
	EXPECT_FALSE(hit->startSolid);
	EXPECT_NEAR(hit->normal.z, 1.0, 1e-12);
	EXPECT_NEAR(hit->distance, 0.0, 1e-12);
	// stops DIST_EPSILON above it
	EXPECT_NEAR(100.0 - 200.0 * hit->fraction - 36.0, TraceEpsilon, 1e-9);

	// from below, a ray
	auto under = tree.Sweep({200.0, 300.0, -50.0}, {0.0, 0.0, 100.0}, {});
	ASSERT_TRUE(under);
	EXPECT_NEAR(under->normal.z, -1.0, 1e-12);

	EXPECT_FALSE(tree.Sweep({1500.0, 500.0, 100.0}, {0.0, 0.0, -200.0}, extents));
	EXPECT_FALSE(tree.Sweep({500.0, 500.0, 100.0}, {0.0, 0.0, -50.0}, extents));

	// standing in it
	auto inside = tree.Sweep({500.0, 500.0, 10.0}, {}, extents);
	ASSERT_TRUE(inside);
	EXPECT_TRUE(inside->startSolid);
	// leaving it upwards is free
	EXPECT_FALSE(tree.Sweep({500.0, 500.0, 10.0}, {0.0, 0.0, 50.0}, extents));
}

TEST(MeshTrace, RaysOnEdgesAndCornersHit)
{
	MeshTraceTree tree(std::make_shared<const TriangleMesh>(Square(1000.0, 0.0)));
	// on the diagonal the two triangles share, on a corner, on an outside edge
	for (auto [x, y] : {std::pair{500.0, 500.0}, std::pair{0.0, 0.0}, std::pair{1000.0, 300.0}})
	{
		auto hit = tree.Sweep({x, y, 100.0}, {0.0, 0.0, -200.0}, {});
		ASSERT_TRUE(hit) << x << " " << y;
		EXPECT_NEAR(hit->normal.z, 1.0, 1e-12);
	}
}

TEST(MeshTrace, SlidesAlongASlope)
{
	auto mesh = Square(1000.0, 0.0);
	// raise one edge: a slope up along x
	mesh.vertices[1].position.z = 500.0;
	mesh.vertices[2].position.z = 500.0;
	MeshTraceTree tree(std::make_shared<const TriangleMesh>(mesh));
	auto hit = tree.Sweep({800.0, 500.0, 600.0}, {0.0, 0.0, -600.0}, {16.0, 16.0, 16.0});
	ASSERT_TRUE(hit);
	EXPECT_LT(hit->normal.x, 0.0);
	EXPECT_GT(hit->normal.z, 0.8);
}

TEST(TriangleMesh, NeighboursSmoothTheEdgeNormals)
{
	// two squares meeting at x = 10, the second tipped up
	auto left = Square(10.0, 0.0);
	TriangleMesh right;
	auto material = right.Material("gm_construct/flatgrass");
	for (auto [x, y, z] : {std::tuple{10.0, 0.0, 0.0}, std::tuple{20.0, 0.0, 10.0}, std::tuple{20.0, 10.0, 10.0}, std::tuple{10.0, 10.0, 0.0}})
		right.vertices.push_back({{x, y, z}, {0.0f, 0.0f}});
	right.triangles.push_back({{0, 2, 1}, material});
	right.triangles.push_back({{0, 3, 2}, material});
	auto alone = VertexNormals(left);
	auto among = VertexNormals(left, &right);
	// vertex 1 is (10, 0, 0), on the shared edge
	EXPECT_NEAR(alone[1].x, 0.0, 1e-12);
	EXPECT_LT(among[1].x, -0.1);
	EXPECT_NEAR(among[0].x, 0.0, 1e-12);
}

TEST(MeshTrace, TheTreeFindsWhatEveryTriangleWould)
{
	auto mesh = std::make_shared<const TriangleMesh>(Hills());
	MeshTraceTree tree(mesh);
	std::uint64_t seed = 12345;
	auto next = [&] {
		seed = seed * 6364136223846793005ull + 1442695040888963407ull;
		return static_cast<double>(seed >> 11) / 9007199254740992.0;
	};
	int hits = 0;
	for (int i = 0; i < 300; ++i)
	{
		math::Vector3d start{next() * 8192.0, next() * 8192.0, 4096.0 + 3000.0 * next()};
		math::Vector3d delta{(next() - 0.5) * 16000.0, (next() - 0.5) * 16000.0, -6000.0 * next()};
		// straight down too, as traces for the ground are
		if (i % 3 == 0)
			delta = {0.0, 0.0, -8000.0};
		math::Vector3d extents = i % 2 ? math::Vector3d{16.0, 16.0, 36.0} : math::Vector3d{};
		auto fast = tree.Sweep(start, delta, extents);
		// every triangle, each as a tree of its own
		std::optional<MeshHit> slow;
		for (const auto& triangle : mesh->triangles)
		{
			auto one = std::make_shared<TriangleMesh>();
			one->materials = mesh->materials;
			for (auto corner : triangle.vertices)
				one->vertices.push_back(mesh->vertices[corner]);
			one->triangles.push_back({{0, 1, 2}, triangle.material});
			auto hit = MeshTraceTree(one).Sweep(start, delta, extents);
			if (hit && (!slow || hit->fraction < slow->fraction))
				slow = hit;
		}
		ASSERT_EQ(fast.has_value(), slow.has_value()) << i;
		if (fast)
		{
			EXPECT_NEAR(fast->fraction, slow->fraction, 1e-9) << i;
			++hits;
		}
	}
	EXPECT_GT(hits, 50);
}
