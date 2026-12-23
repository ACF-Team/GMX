#include "mesh_makers.h"

#include "editor/mesh_bevel.h"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdio>
#include <optional>

using namespace gmx::editor;
using namespace gmx::editor::makers;

namespace
{
	void SelectEdges(EditMesh& mesh, auto&& which)
	{
		mesh.SelectNone();
		for (const auto e : mesh.Edges())
			mesh.SelectEdge(e, which(e));
	}

	using Width = Bevel::Width;

	EditMesh Bevelled(const EditMesh& mesh, const Bevel::Options& options, double amount)
	{
		Bevel bevel(mesh, options);
		bevel.Set(amount);
		return std::move(bevel.Mesh());
	}

	int CountSizes(const EditMesh& mesh, Index size)
	{
		int count = 0;
		for (const auto f : mesh.Faces())
			count += mesh.FaceSize(f) == size;
		return count;
	}
}

TEST(MeshBevel, AllEdgesOfABox)
{
	auto mesh = Cube();
	SelectEdges(mesh, [](Index) { return true; });
	auto limit = [&](Width kind) { return Bevel(mesh, {false, 1, 0.5, kind}).Limit(); };
	EXPECT_NEAR(limit(Width::Offset), 32.0, 1.0e-9);
	EXPECT_NEAR(limit(Width::Width), 32.0 * std::sqrt(2.0), 1.0e-9);
	EXPECT_NEAR(limit(Width::Depth), 32.0 / std::sqrt(2.0), 1.0e-9);
	EXPECT_NEAR(limit(Width::Percent), 50.0, 1.0e-9);
	Bevel bevel(mesh, {false, 1});
	for (const double by : {8.0, 4.0})
	{
		bevel.Set(by);
		const auto& now = bevel.Mesh();
		EXPECT_EQ(now.Check(), "");
		EXPECT_EQ(Open(now), "");
		EXPECT_EQ(now.FaceCount(), 6u + 12u + 8u);
		EXPECT_EQ(now.VertexCount(), 24u);
		EXPECT_EQ(CountSizes(now, 3), 8);
		// what's cut off each edge, without counting the corners more than once
		EXPECT_NEAR(Volume(now), 64.0 * 64.0 * 64.0 - 12.0 * (64.0 - 2.0 * by) * by * by / 2.0 - 8.0 * by * by * by * 5.0 / 6.0, 1.0e-6);
	}
	// as far as it goes, and the double vertices gone
	bevel.Set(100.0);
	bevel.Finish();
	EXPECT_EQ(bevel.Mesh().Check(), "");
	EXPECT_EQ(Open(bevel.Mesh()), "");
	EXPECT_EQ(bevel.Mesh().VertexCount(), 6u);
	EXPECT_EQ(bevel.Mesh().FaceCount(), 8u);
}

TEST(MeshBevel, RoundCornersAreASphere)
{
	auto mesh = Cube();
	SelectEdges(mesh, [](Index) { return true; });
	for (const int segments : {2, 3, 4, 7, 12})
	{
		const auto now = Bevelled(mesh, {false, segments, 0.5, Width::Offset}, 16.0);
		EXPECT_EQ(now.Check(), "");
		EXPECT_EQ(Open(now), "");
		EXPECT_EQ(Crossing(now), "");
		for (const auto v : now.Vertices())
		{
			auto at = now.Position(v) - Vector3d(32, 32, 32);
			Vector3d off;
			for (std::size_t i = 0; i < 3; ++i)
				off[i] = std::max(0.0, std::abs(at[i]) - 16.0);
			EXPECT_NEAR(Length(off), 16.0, 1.0e-6) << segments;
		}
		for (const auto f : now.Faces())
			EXPECT_GT(Dot(now.FaceNormal(f), now.FaceCentre(f) - Vector3d(32, 32, 32)), 0.0);
	}
	// square ones leave the box as it is
	const auto square = Bevelled(mesh, {false, 4, 1.0, Width::Offset}, 16.0);
	EXPECT_NEAR(Volume(square), 64.0 * 64.0 * 64.0, 1.0e-3);
	const auto flat = Bevelled(mesh, {false, 4, 0.25, Width::Offset}, 16.0);
	const auto one = Bevelled(mesh, {false, 1, 0.5, Width::Offset}, 16.0);
	EXPECT_NEAR(Volume(flat), Volume(one), 1.0);
}

TEST(MeshBevel, OneEdgeGoesIntoTheFacesAtItsEnds)
{
	auto mesh = Cube();
	const auto edge = mesh.FindEdge(0, 4);
	SelectEdges(mesh, [&](Index e) { return e == edge; });
	for (const int segments : {1, 2, 5})
	{
		const auto now = Bevelled(mesh, {false, segments, 0.5, Width::Offset}, 8.0);
		EXPECT_EQ(now.Check(), "");
		EXPECT_EQ(Open(now), "");
		EXPECT_EQ(now.FaceCount(), 6u + static_cast<Index>(segments));
		EXPECT_EQ(CountSizes(now, static_cast<Index>(4 + segments)), segments == 1 ? 2 : 2);
		EXPECT_EQ(SelectedFaces(now).size(), static_cast<std::size_t>(segments));
	}
	const auto width = Bevelled(mesh, {false, 1, 0.5, Width::Width}, 8.0);
	EXPECT_NEAR(width.FaceArea(SelectedFaces(width)[0]), 8.0 * 64.0, 1.0e-6);
	const auto depth = Bevelled(mesh, {false, 1, 0.5, Width::Depth}, 8.0);
	EXPECT_NEAR(Volume(depth), 64.0 * 64.0 * 64.0 - 64.0 * 64.0, 1.0e-6);
}

TEST(MeshBevel, ALoopOfEdgesStaysALoop)
{
	auto mesh = Cube();
	SelectEdges(mesh, [&](Index e) { return mesh.Position(mesh.EdgeVertex(e, 0)).z == 64.0 && mesh.Position(mesh.EdgeVertex(e, 1)).z == 64.0; });
	const auto now = Bevelled(mesh, {false, 3, 0.5, Width::Offset}, 8.0);
	EXPECT_EQ(now.Check(), "");
	EXPECT_EQ(Open(now), "");
	EXPECT_EQ(now.FaceCount(), 6u + 12u);
	EXPECT_EQ(CountSizes(now, 4), 18);
}

TEST(MeshBevel, VerticesOfABox)
{
	auto mesh = Cube();
	mesh.SelectNone();
	for (const auto v : mesh.Vertices())
		mesh.SelectVertex(v, true);
	const auto now = Bevelled(mesh, {true, 1, 0.5, Width::Offset}, 12.0);
	EXPECT_EQ(now.Check(), "");
	EXPECT_EQ(Open(now), "");
	EXPECT_EQ(now.FaceCount(), 14u);
	EXPECT_EQ(CountSizes(now, 8), 6);
	EXPECT_NEAR(Volume(now), 64.0 * 64.0 * 64.0 - 8.0 * 12.0 * 12.0 * 12.0 / 6.0, 1.0e-6);
	for (const int segments : {2, 3, 6})
	{
		const auto round = Bevelled(mesh, {true, segments, 0.5, Width::Offset}, 12.0);
		EXPECT_EQ(Open(round), "");
		EXPECT_EQ(Crossing(round), "");
	}
}

TEST(MeshBevel, KeepsTheTextureAcross)
{
	auto mesh = Cube();
	for (const bool world : {false, true})
	{
		for (const auto f : mesh.Faces())
		{
			for (const auto l : mesh.FaceLoops(f))
			{
				const auto at = mesh.Position(mesh.LoopVertex(l));
				// joined over the edge between two sides
				mesh.SetUv(l, {static_cast<float>((at.x - at.y) * 4.0), static_cast<float>(at.z * -4.0)});
			}
			if (world)
				PutWorldTexture(mesh, f);
		}
		const auto edge = mesh.FindEdge(0, 4);
		SelectEdges(mesh, [&](Index e) { return e == edge; });
		const auto now = Bevelled(mesh, {false, 4, 0.5, Width::Offset}, 16.0);
		EXPECT_EQ(Finite(now), "");
		int apart = 0;
		for (const auto e : now.Edges())
		{
			const auto l = now.EdgeLoop(e), m = now.RadialLoop(l);
			if (!now.FaceSelected(now.LoopFace(l)) && !now.FaceSelected(now.LoopFace(m)))
				continue;
			const bool along = std::abs(now.Position(now.EdgeVertex(e, 0)).z - now.Position(now.EdgeVertex(e, 1)).z) > 1.0;
			if (along && (Length(TexelAt(now, l) - TexelAt(now, now.NextLoop(m))) > 0.01 || Length(TexelAt(now, now.NextLoop(l)) - TexelAt(now, m)) > 0.01))
				++apart;
		}
		EXPECT_EQ(apart, world ? 1 : 0);
	}
}

TEST(MeshBevel, NeverOpensOrCrosses)
{
	int near = 0, far = 0, tried = 0;
	for (int seed = 0; seed < 2000; ++seed)
	{
		Random random(static_cast<unsigned>(seed));
		auto mesh = Solid(random, seed, seed % 2 == 0);
		makers::Dress(mesh, random);
		const bool vertices = Whole(random, 0, 3) == 0;
		const int oneIn = Whole(random, 1, 5);
		SelectEdges(mesh, [&](Index) { return Whole(random, 1, oneIn) == 1; });
		if (vertices)
		{
			mesh.SelectNone();
			for (const auto v : mesh.Vertices())
				mesh.SelectVertex(v, Whole(random, 1, oneIn) == 1);
		}
		const int segments = Whole(random, 0, 1) ? 1 : Whole(random, 2, 6);
		const auto kind = static_cast<Width>(Whole(random, 0, 3));
		const double profile = Whole(random, 0, 2) ? 0.5 : Between(random, 0.0, 1.0);
		Bevel bevel(mesh, {vertices, segments, profile, kind});
		if (!bevel.Any())
			continue;
		const double limit = bevel.Limit();
		ASSERT_TRUE(limit > 0.0 || seed % 2) << seed;
		const double amount = limit * (Whole(random, 0, 2) ? Between(random, 0.05, 0.95) : 2.0);
		bevel.Set(amount);
		const auto& now = bevel.Mesh();
		ASSERT_EQ(now.Check(), "") << seed;
		ASSERT_EQ(Open(now), "") << seed;
		ASSERT_EQ(Finite(now), "") << seed;
		// one that's dented already can run into itself further on
		if (seed % 2 == 0 && Crossing(mesh).empty())
		{
			++tried;
			far += !Crossing(now).empty();
			bevel.Set(std::min(amount, limit) * 0.02);
			near += !Crossing(now).empty();
			bevel.Set(amount);
		}
		bevel.Finish();
		ASSERT_EQ(bevel.Mesh().Check(), "") << seed;
	}
	EXPECT_GT(tried, 600);
	EXPECT_LE(near, 2);
	EXPECT_LT(far * 50, tried);
}

TEST(MeshBevel, OpenAndTangledMeshesStayWhole)
{
	for (int seed = 0; seed < 1500; ++seed)
	{
		Random random(static_cast<unsigned>(seed) + 70000);
		auto mesh = seed % 3 ? Solid(random, seed) : Grid(Whole(random, 1, 4), Whole(random, 1, 4));
		makers::Dress(mesh, random);
		for (int i = Whole(random, 0, 3); i > 0; --i)
		{
			const auto f = static_cast<Index>(Whole(random, 0, static_cast<int>(mesh.FaceEnd()) - 1));
			if (mesh.HasFace(f))
				mesh.RemoveFace(f);
		}
		std::vector<Index> all;
		for (const auto v : mesh.Vertices())
			all.push_back(v);
		auto any = [&] { return all[static_cast<std::size_t>(Whole(random, 0, static_cast<int>(all.size()) - 1))]; };
		for (int i = Whole(random, 0, 2); i > 0; --i)
			mesh.AddFace(std::vector{any(), any(), any()});
		for (int i = Whole(random, 0, 2); i > 0; --i)
			mesh.AddEdge(any(), any());
		for (const auto f : mesh.Faces())
		{
			if (Whole(random, 0, 12) == 0)
				mesh.Flip(f);
		}
		const bool vertices = Whole(random, 0, 2) == 0;
		const int oneIn = Whole(random, 1, 4);
		SelectEdges(mesh, [&](Index) { return Whole(random, 1, oneIn) == 1; });
		if (vertices)
		{
			for (const auto v : mesh.Vertices())
				mesh.SelectVertex(v, Whole(random, 1, oneIn) == 1);
		}
		const auto faces = mesh.FaceCount();
		Bevel bevel(mesh, {vertices, Whole(random, 1, 5), Between(random, 0.0, 1.0), static_cast<Width>(Whole(random, 0, 3))});
		bevel.Set(Between(random, 0.5, 30.0), Whole(random, 0, 3) != 0, Whole(random, -1, 1));
		ASSERT_EQ(bevel.Mesh().Check(), "") << seed;
		ASSERT_EQ(Finite(bevel.Mesh()), "") << seed;
		ASSERT_GE(bevel.Mesh().FaceCount(), faces) << seed;
		bevel.Finish();
		ASSERT_EQ(bevel.Mesh().Check(), "") << seed;
	}
}

TEST(MeshBevel, DISABLED_Speed)
{
	auto time = [](const char* what, auto&& fn) {
		const auto start = std::chrono::steady_clock::now();
		fn();
		std::printf("%-40s %8.1f ms\n", what, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
	};
	auto run = [&](const char* name, const EditMesh& mesh, const Bevel::Options& options) {
		std::printf("%s, %u faces\n", name, mesh.FaceCount());
		EditMesh copy;
		time("copy", [&] { copy = mesh; });
		std::optional<Bevel> bevel;
		time("made", [&] { bevel.emplace(std::move(copy), options); });
		time("limit", [&] { bevel->Limit(); });
		time("set", [&] { bevel->Set(0.5); });
		time("to", [&] { (void)bevel->Mesh().To(nullptr, EditMesh::Corners::Kept); });
		time("set", [&] { bevel->Set(0.6); });
		time("to", [&] { (void)bevel->Mesh().To(nullptr, EditMesh::Corners::Kept); });
	};
	auto torus = Torus(300, 100, 4096.0, 1024.0);
	SelectEdges(torus, [](Index) { return true; });
	run("all edges", torus, {false, 1});
	run("all edges, 4 segments", torus, {false, 4});
	auto grid = Grid(1000, 1000);
	SelectEdges(grid, [](Index e) { return e == 1000000; });
	run("one edge", grid, {false, 4});
	std::vector<Index> faces{500500};
	SelectFaces(grid, faces);
	std::optional<Extrusion> extrusion;
	time("extrude one face", [&] { extrusion.emplace(grid, Extrusion::Kind::Region); });
	time("move", [&] { extrusion->Move({0, 0, 8}, true); });
	time("to", [&] { (void)extrusion->Mesh().To(nullptr, EditMesh::Corners::Kept); });
	time("move", [&] { extrusion->Move({0, 0, 9}, true); });
	time("to", [&] { (void)extrusion->Mesh().To(nullptr, EditMesh::Corners::Kept); });
	std::optional<Inset> inset;
	time("inset one face", [&] { inset.emplace(grid, Inset::Options{}); });
	time("set", [&] { inset->Set({4.0, 0.0, true, false}); });
	time("to", [&] { (void)inset->Mesh().To(nullptr, EditMesh::Corners::Kept); });
	for (const auto f : torus.Faces())
		torus.SelectFace(f, true);
	time("inset 30000 faces", [&] { inset.emplace(torus, Inset::Options{false, true, true}); });
	time("set", [&] { inset->Set({4.0, 0.0, true, false}); });
}
