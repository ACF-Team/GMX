#include "mesh_makers.h"

#include <gtest/gtest.h>

#include <set>

using namespace gmx::editor;
using namespace gmx::editor::makers;

namespace
{
	constexpr auto None = EditMesh::None;

	void ExpectNear(const Vector3d& a, const Vector3d& b, double by = 1.0e-9)
	{
		EXPECT_NEAR(a.x, b.x, by);
		EXPECT_NEAR(a.y, b.y, by);
		EXPECT_NEAR(a.z, b.z, by);
	}

	Index FaceFacing(const EditMesh& mesh, const Vector3d& way)
	{
		for (const auto f : mesh.Faces())
		{
			if (Dot(mesh.FaceNormal(f), way) > 0.999)
				return f;
		}
		return None;
	}

	/// How far apart both faces' textures are along the edge between them
	double Apart(const EditMesh& mesh, Index f, Index g)
	{
		double most = -1.0;
		for (const auto l : mesh.FaceLoops(f))
		{
			const auto m = mesh.FindLoop(g, mesh.LoopVertex(l));
			if (m != None)
				most = std::max(most, Length(TexelAt(mesh, l) - TexelAt(mesh, m)));
		}
		return most;
	}
}

TEST(FaceTools, ExtrudesAFaceOfABox)
{
	Random random(1);
	for (const bool world : {false, true})
	{
		auto mesh = Cube();
		for (const auto f : mesh.Faces())
		{
			if (world)
				PutWorldTexture(mesh, f);
			else
			{
				// each side's picture joined to the others round it
				for (const auto l : mesh.FaceLoops(f))
				{
					const auto at = mesh.Position(mesh.LoopVertex(l));
					mesh.SetUv(l, {static_cast<float>((at.x + at.y) * 4.0), static_cast<float>(at.z * -4.0)});
				}
			}
		}
		mesh.SetMaterial(FaceFacing(mesh, {0, 0, 1}), 1);
		SelectFaces(mesh, std::vector{FaceFacing(mesh, {0, 0, 1})});
		Extrusion extrusion(mesh, Extrusion::Kind::Region);
		for (const double by : {5.0, -10.0, 16.0})
		{
			extrusion.Move({0, 0, by}, true);
			auto& now = extrusion.Mesh();
			EXPECT_EQ(now.Check(), "");
			EXPECT_EQ(Open(now), "");
			EXPECT_EQ(now.FaceCount(), 10u);
			EXPECT_EQ(now.VertexCount(), 12u);
			EXPECT_EQ(SelectedFaces(now).size(), 1u);
			EXPECT_NEAR(Volume(now), 64.0 * 64.0 * (64.0 + by), 1.0e-6);
		}
		auto& now = extrusion.Mesh();
		// the walls go on from the sides
		for (const auto f : now.Faces())
		{
			if (now.FaceCentre(f).z != 72.0)
				continue;
			EXPECT_EQ(now.Material(f), 0u);
			for (const auto g : now.Faces())
			{
				if (now.FaceCentre(g).z == 32.0 && Dot(now.FaceNormal(f), now.FaceNormal(g)) > 0.9)
					EXPECT_LT(Apart(now, f, g), 1.0e-3);
			}
			const auto l = now.FaceLoop(f);
			const auto across = now.Position(now.LoopVertex(now.NextLoop(l))) - now.Position(now.LoopVertex(l));
			EXPECT_NEAR(Length(TexelAt(now, now.NextLoop(l)) - TexelAt(now, l)), Length(across) * 4.0, 1.0e-3);
		}
	}
}

TEST(FaceTools, WallsInAFlatWallFoldItsTexture)
{
	for (const bool world : {false, true})
	{
		auto mesh = Grid(3, 3);
		for (const auto f : mesh.Faces())
		{
			for (const auto l : mesh.FaceLoops(f))
			{
				const auto at = mesh.Position(mesh.LoopVertex(l));
				mesh.SetUv(l, {static_cast<float>(at.x * 4.0 + 7.0), static_cast<float>(at.y * -4.0)});
			}
			if (world)
				PutWorldTexture(mesh, f);
		}
		SelectFaces(mesh, std::vector<Index>{4});
		Extrusion extrusion(mesh, Extrusion::Kind::Region);
		extrusion.Move({0, 0, 8}, true);
		auto& now = extrusion.Mesh();
		const auto cap = SelectedFaces(now)[0];
		int walls = 0;
		for (const auto f : now.Faces())
		{
			if (std::abs(now.FaceNormal(f).z) > 0.1)
				continue;
			++walls;
			// joined to the wall it's in, and as big
			double joined = 1.0e9;
			for (const auto g : now.Faces())
			{
				if (const double apart = Apart(now, f, g); g != f && g != cap && now.FaceCentre(g).z == 0.0 && apart >= 0.0 && now.FindLoop(g, now.LoopVertex(now.FaceLoop(f))) != None)
					joined = std::min(joined, apart);
			}
			EXPECT_LT(joined, 1.0e-3);
			for (const auto l : now.FaceLoops(f))
				EXPECT_NEAR(Length(TexelAt(now, now.NextLoop(l)) - TexelAt(now, l)), Length(now.Position(now.LoopVertex(now.NextLoop(l))) - now.Position(now.LoopVertex(l))) * 4.0, 1.0e-3);
		}
		EXPECT_EQ(walls, 4);
	}
}

TEST(FaceTools, ASheetBecomesASolidEitherWay)
{
	auto mesh = Grid(3, 2);
	SelectFaces(mesh, std::vector<Index>{0, 1, 2, 3, 4, 5});
	Extrusion extrusion(mesh, Extrusion::Kind::Region);
	for (const double by : {8.0, -8.0, 8.0})
	{
		extrusion.Move({0, 0, by}, true);
		EXPECT_EQ(extrusion.Mesh().Check(), "");
		EXPECT_EQ(Open(extrusion.Mesh()), "");
		EXPECT_NEAR(Volume(extrusion.Mesh()), 48.0 * 32.0 * 8.0, 1.0e-6);
	}
}

TEST(FaceTools, ExtrudesEdgesAndVertices)
{
	auto mesh = Grid(1, 1);
	for (const auto e : mesh.Edges())
		mesh.SelectEdge(e, true);
	Extrusion sides(mesh, Extrusion::Kind::Edges);
	sides.Move({0, 0, -8}, true);
	EXPECT_EQ(sides.Mesh().Check(), "");
	EXPECT_EQ(sides.Mesh().FaceCount(), 5u);
	for (const auto e : sides.Mesh().Edges())
		EXPECT_TRUE(sides.Mesh().IsBoundary(e) || sides.Mesh().IsContinuous(e));

	// a loose ring faces out both ways
	hammermesh::MeshData data;
	for (const double by : {8.0, -8.0})
	{
		auto ring = EditMesh::From(data);
		for (int i = 0; i < 6; ++i)
			ring.AddVertex({std::cos(i * 1.0472) * 32.0, std::sin(i * 1.0472) * 32.0, 0.0});
		for (Index i = 0; i < 6; ++i)
			ring.SelectEdge(i % 2 ? ring.AddEdge(i, (i + 1) % 6) : ring.AddEdge((i + 1) % 6, i), true);
		Extrusion walls(ring, Extrusion::Kind::Region);
		walls.Move({0, 0, by}, true);
		EXPECT_EQ(walls.Mesh().FaceCount(), 6u);
		for (const auto f : walls.Mesh().Faces())
			EXPECT_GT(Dot(walls.Mesh().FaceNormal(f), walls.Mesh().FaceCentre(f)), 0.0);
	}

	auto points = EditMesh::From(data);
	points.SelectVertex(points.AddVertex({1, 2, 3}), true);
	Extrusion line(points, Extrusion::Kind::Region);
	line.Move({8, 0, 0}, true);
	EXPECT_EQ(line.Mesh().EdgeCount(), 1u);
	EXPECT_TRUE(line.Mesh().VertexSelected(1));
	EXPECT_FALSE(line.Mesh().VertexSelected(0));
	EXPECT_FALSE(Extrusion(Cube(), Extrusion::Kind::Region).Any());
}

TEST(FaceTools, PushesFacesEvenly)
{
	auto mesh = Cube();
	SelectFaces(mesh, std::vector{FaceFacing(mesh, {0, 0, 1}), FaceFacing(mesh, {1, 0, 0})});
	Extrusion extrusion(mesh, Extrusion::Kind::Region);
	extrusion.Push(8.0, true);
	EXPECT_EQ(Open(extrusion.Mesh()), "");
	double high = 0.0, wide = 0.0;
	for (const auto v : extrusion.Mesh().Vertices())
	{
		high = std::max(high, extrusion.Mesh().Position(v).z);
		wide = std::max(wide, extrusion.Mesh().Position(v).x);
	}
	EXPECT_NEAR(high, 72.0, 1.0e-9);
	EXPECT_NEAR(wide, 72.0, 1.0e-9);

	// a closed one gets a hollow inside
	SelectFaces(mesh, std::vector<Index>{0, 1, 2, 3, 4, 5});
	Extrusion shell(mesh, Extrusion::Kind::Shell);
	shell.Push(-8.0, true);
	EXPECT_EQ(shell.Mesh().Check(), "");
	EXPECT_EQ(shell.Mesh().FaceCount(), 12u);
	EXPECT_NEAR(Volume(shell.Mesh()), 64.0 * 64.0 * 64.0 - 48.0 * 48.0 * 48.0, 1.0e-6);
}

TEST(FaceTools, InsetsEvenly)
{
	// a corner that isn't square, and one that goes in
	auto mesh = Make({{0, 0, 0}, {0, 64, 0}, {40, 96, 0}, {64, 32, 0}, {96, 32, 0}, {96, 0, 0}}, {{0, 1, 2, 3, 4, 5}});
	const auto normal = mesh.FaceNormal(0);
	EXPECT_NEAR(normal.z, 1.0, 1.0e-9);
	SelectFaces(mesh, std::vector<Index>{0});
	Inset inset(mesh, {});
	inset.Set({6.0, 0.0, true, false});
	auto& now = inset.Mesh();
	EXPECT_EQ(now.Check(), "");
	EXPECT_EQ(now.FaceCount(), 7u);
	const auto cap = SelectedFaces(now);
	ASSERT_EQ(cap.size(), 1u);
	for (const auto f : now.Faces())
	{
		EXPECT_NEAR(now.FaceNormal(f).z, 1.0, 1.0e-9);
		if (f == cap[0])
			continue;
		// both edges of the rim 6 apart
		std::vector<Vector3d> at;
		for (const auto v : now.FaceVertices(f))
			at.push_back(now.Position(v));
		const auto along = gmx::math::Normalized(at[1] - at[0]);
		for (const int i : {2, 3})
			EXPECT_NEAR(Length(Cross(at[static_cast<std::size_t>(i)] - at[0], along)), 6.0, 1.0e-9);
	}
}

TEST(FaceTools, InsetKeepsTheTexture)
{
	Random random(5);
	for (int i = 0; i < 40; ++i)
	{
		auto mesh = Grid(3, 3);
		for (const auto f : mesh.Faces())
		{
			for (const auto l : mesh.FaceLoops(f))
			{
				const auto at = mesh.Position(mesh.LoopVertex(l));
				mesh.SetUv(l, {static_cast<float>(at.x * 4.0 + at.y), static_cast<float>(at.y * -4.0)});
			}
			if (i % 2)
				PutWorldTexture(mesh, f);
		}
		SelectSome(mesh, random, 3);
		Inset inset(mesh, {Whole(random, 0, 1) == 1, Whole(random, 0, 1) == 1, Whole(random, 0, 1) == 1});
		inset.Set({Between(random, 0.5, 6.0), 0.0, true, false});
		const auto& now = inset.Mesh();
		for (const auto f : now.Faces())
		{
			EXPECT_GE(now.FaceNormal(f).z, 0.0);
			for (const auto l : now.FaceLoops(f))
			{
				const auto at = now.Position(now.LoopVertex(l));
				const auto texel = TexelAt(now, l);
				EXPECT_NEAR(texel.x, at.x * 4.0 + (i % 2 ? 0.0 : at.y), 1.0e-3) << i;
				EXPECT_NEAR(texel.y, at.y * -4.0, 1.0e-3) << i;
			}
		}
	}
}

TEST(FaceTools, OutsetsRoundAFace)
{
	auto mesh = Grid(3, 3);
	SelectFaces(mesh, std::vector<Index>{4});
	Inset inset(mesh, {true, false, true});
	inset.Set({4.0, 0.0, true, false});
	EXPECT_EQ(inset.Mesh().Check(), "");
	EXPECT_EQ(inset.Mesh().FaceCount(), 13u);
	const auto face = SelectedFaces(inset.Mesh());
	ASSERT_EQ(face.size(), 1u);
	EXPECT_NEAR(inset.Mesh().FaceArea(face[0]), 256.0, 1.0e-9);
	double all = 0.0;
	for (const auto f : inset.Mesh().Faces())
	{
		EXPECT_GT(inset.Mesh().FaceNormal(f).z, 0.99);
		all += inset.Mesh().FaceArea(f);
	}
	EXPECT_NEAR(all, 48.0 * 48.0, 1.0e-6);
}

TEST(FaceTools, SelectedSolidsStayClosed)
{
	for (int seed = 0; seed < 1500; ++seed)
	{
		Random random(static_cast<unsigned>(seed));
		auto mesh = Solid(random, seed);
		ASSERT_EQ(mesh.Check(), "") << seed;
		ASSERT_EQ(Open(mesh), "") << seed;
		makers::Dress(mesh, random);
		SelectSome(mesh, random, Whole(random, 1, 4));
		const int what = Whole(random, 0, 9);
		EditMesh now;
		if (what < 3)
		{
			constexpr Extrusion::Kind kinds[] = {Extrusion::Kind::Region, Extrusion::Kind::Faces, Extrusion::Kind::Shell};
			Extrusion extrusion(mesh, kinds[what]);
			for (int i = 0; i < 2; ++i)
			{
				if (Whole(random, 0, 1))
					extrusion.Move({Between(random, -20, 20), Between(random, -20, 20), Between(random, -20, 20)}, true);
				else
					extrusion.Push(Between(random, -8, 8), true);
			}
			now = std::move(extrusion.Mesh());
		}
		else if (what < 7)
		{
			Inset inset(mesh, {Whole(random, 0, 1) == 1, Whole(random, 0, 1) == 1, Whole(random, 0, 1) == 1});
			for (int i = 0; i < 2; ++i)
				inset.Set({Between(random, 0, 8), Whole(random, 0, 1) ? 0.0 : Between(random, -8, 8), Whole(random, 0, 1) == 1, Whole(random, 0, 1) == 1});
			now = std::move(inset.Mesh());
		}
		else
		{
			now = mesh;
			if (what == 7)
				Triangulate(now, static_cast<QuadCut>(Whole(random, 0, 4)), static_cast<PolygonCut>(Whole(random, 0, 1)));
			else if (what == 8)
				Poke(now, Between(random, -4, 4), Whole(random, 0, 1) == 1);
			else
			{
				Triangulate(now, QuadCut::Beauty, PolygonCut::Beauty);
				ToQuads(now, {});
			}
		}
		ASSERT_EQ(now.Check(), "") << seed << " " << what;
		ASSERT_EQ(Open(now), "") << seed << " " << what;
		ASSERT_EQ(Finite(now), "") << seed << " " << what;
	}
}

TEST(FaceTools, AnythingSelectedKeepsAMeshWhole)
{
	for (int seed = 0; seed < 1500; ++seed)
	{
		Random random(static_cast<unsigned>(seed) + 90000);
		auto mesh = seed % 3 ? Solid(random, seed) : Grid(Whole(random, 1, 5), Whole(random, 1, 5));
		makers::Dress(mesh, random);
		// holes, fins, loose edges and vertices, faces the wrong way round
		for (int i = Whole(random, 0, 3); i > 0; --i)
		{
			const auto f = static_cast<Index>(Whole(random, 0, static_cast<int>(mesh.FaceEnd()) - 1));
			if (mesh.HasFace(f))
				mesh.RemoveFace(f);
		}
		std::vector<Index> vertices;
		for (const auto v : mesh.Vertices())
			vertices.push_back(v);
		auto any = [&] { return vertices[static_cast<std::size_t>(Whole(random, 0, static_cast<int>(vertices.size()) - 1))]; };
		for (int i = Whole(random, 0, 3); i > 0; --i)
			mesh.AddFace(std::vector{any(), any(), any()});
		for (int i = Whole(random, 0, 3); i > 0; --i)
			mesh.AddEdge(any(), any());
		if (Whole(random, 0, 1))
			mesh.AddVertex({1, 2, 3});
		for (const auto f : mesh.Faces())
		{
			if (Whole(random, 0, 9) == 0)
				mesh.Flip(f);
		}
		mesh.SelectNone();
		const int mode = Whole(random, 0, 2);
		const int oneIn = Whole(random, 1, 4);
		if (mode == 0)
		{
			for (const auto v : mesh.Vertices())
				mesh.SelectVertex(v, Whole(random, 1, oneIn) == 1);
		}
		else if (mode == 1)
		{
			for (const auto e : mesh.Edges())
				mesh.SelectEdge(e, Whole(random, 1, oneIn) == 1);
		}
		else
			SelectSome(mesh, random, oneIn);
		mesh.FlushSelection(static_cast<EditMesh::SelectMode>(mode));
		const int what = Whole(random, 0, 14);
		if (what < 5)
		{
			Extrusion extrusion(mesh, static_cast<Extrusion::Kind>(what));
			extrusion.Move({Between(random, -20, 20), Between(random, -20, 20), Between(random, -20, 20)}, true);
			extrusion.Push(Between(random, -8, 8), Whole(random, 0, 1) == 1);
			mesh = std::move(extrusion.Mesh());
		}
		else if (what < 8)
		{
			Inset inset(mesh, {Whole(random, 0, 1) == 1, Whole(random, 0, 1) == 1, Whole(random, 0, 1) == 1});
			inset.Set({Between(random, 0, 8), Between(random, -8, 8), Whole(random, 0, 1) == 1, Whole(random, 0, 1) == 1});
			mesh = std::move(inset.Mesh());
		}
		else if (what == 8)
			Triangulate(mesh, static_cast<QuadCut>(Whole(random, 0, 4)), PolygonCut::Beauty);
		else if (what == 9)
			Poke(mesh, 1.0, false);
		else if (what == 10)
			Recalculate(mesh, Whole(random, 0, 1) == 1);
		else if (what == 11)
			MergeByDistance(mesh, Between(random, 0, 30), Whole(random, 0, 1) == 1);
		else if (what == 12)
			DeleteLoose(mesh, true, true, Whole(random, 0, 1) == 1);
		else if (what == 13)
			DissolveDegenerate(mesh, Between(random, 0, 20));
		else
			ShadeFaces(mesh, static_cast<Shade>(Whole(random, 0, 2)));
		ASSERT_EQ(mesh.Check(), "") << seed << " " << what;
		ASSERT_EQ(Finite(mesh), "") << seed << " " << what;
	}
}

TEST(FaceTools, TrianglesAndBack)
{
	auto mesh = Grid(8, 8);
	std::vector<Index> all;
	for (const auto f : mesh.Faces())
		all.push_back(f);
	SelectFaces(mesh, all);
	for (const auto cut : {QuadCut::Beauty, QuadCut::Alternate})
	{
		ASSERT_TRUE(Triangulate(mesh, cut, PolygonCut::Beauty));
		EXPECT_EQ(mesh.FaceCount(), 128u);
		ASSERT_TRUE(ToQuads(mesh, {}));
		EXPECT_EQ(mesh.FaceCount(), 64u);
		EXPECT_EQ(mesh.Check(), "");
		for (const auto f : mesh.Faces())
			EXPECT_NEAR(mesh.FaceArea(f), 256.0, 1.0e-9);
	}
	EXPECT_FALSE(ToQuads(mesh, {}));
}

TEST(FaceTools, RecalculatesOutsideAndIn)
{
	Random random(3);
	for (int i = 0; i < 60; ++i)
	{
		auto mesh = Solid(random, i);
		const double before = Volume(mesh);
		std::vector<Index> all;
		for (const auto f : mesh.Faces())
		{
			all.push_back(f);
			if (Whole(random, 0, 1))
				mesh.Flip(f);
		}
		SelectFaces(mesh, all);
		Recalculate(mesh, false);
		EXPECT_NEAR(Volume(mesh), before, 1.0e-3) << i;
		EXPECT_EQ(Open(mesh), "");
		Recalculate(mesh, true);
		EXPECT_NEAR(Volume(mesh), -before, 1.0e-3) << i;
		EXPECT_FALSE(Recalculate(mesh, true));
	}
}

TEST(FaceTools, CleansUp)
{
	auto mesh = Grid(2, 1);
	const auto extra = mesh.AddVertex({0.05, 0, 0});
	mesh.AddEdge(extra, mesh.AddVertex({0, 0, 40}));
	mesh.AddVertex({9, 9, 9});
	for (const auto v : mesh.Vertices())
		mesh.SelectVertex(v, true);
	mesh.FlushSelection(EditMesh::SelectMode::Vertices);
	auto merged = mesh;
	EXPECT_EQ(MergeByDistance(merged, 0.1, false), 1u);
	EXPECT_EQ(merged.Check(), "");
	EXPECT_TRUE(DeleteLoose(mesh, true, true, false));
	EXPECT_EQ(mesh.VertexCount(), 6u);
	EXPECT_FALSE(DeleteLoose(mesh, true, true, false));

	// a sliver between two squares
	auto sliver = Make({{0, 0, 0}, {0, 16, 0}, {16, 16, 0}, {16, 0, 0}, {16, 8, 0}, {32, 0, 0}, {32, 16, 0}}, {{0, 1, 2, 3}, {3, 2, 4}, {3, 4, 5}, {4, 2, 6, 5}});
	std::vector<Index> all{0, 1, 2, 3};
	SelectFaces(sliver, all);
	EXPECT_TRUE(DissolveDegenerate(sliver, 0.1));
	EXPECT_EQ(sliver.Check(), "");
	EXPECT_EQ(sliver.FaceCount(), 3u);
	int borders = 0;
	for (const auto e : sliver.Edges())
		borders += sliver.IsBoundary(e);
	EXPECT_EQ(borders, 6);
}

TEST(FaceTools, ShadesFlatAndSmooth)
{
	Random random(8);
	auto mesh = Torus(12, 8);
	std::vector<Index> all;
	for (const auto f : mesh.Faces())
		all.push_back(f);
	SelectFaces(mesh, all);
	EXPECT_TRUE(ShadeFaces(mesh, Shade::Flat));
	for (const auto v : mesh.Vertices())
	{
		std::uint32_t taken = 0;
		for (const auto f : mesh.VertexFaces(v))
		{
			EXPECT_TRUE(mesh.Smoothing(f));
			EXPECT_FALSE(mesh.Smoothing(f) & taken);
			taken |= mesh.Smoothing(f);
		}
	}
	EXPECT_FALSE(ShadeFaces(mesh, Shade::Flat));
	EXPECT_TRUE(ShadeFaces(mesh, Shade::Smooth));
	EXPECT_TRUE(ShadeFaces(mesh, Shade::Auto));
	EXPECT_EQ(mesh.Smoothing(0), 0u);
}

TEST(FaceTools, FarFromTheMiddle)
{
	auto mesh = Cube(64.0, {1000000.0, -1000000.0, 1000000.0});
	for (const auto f : mesh.Faces())
		PutWorldTexture(mesh, f);
	SelectFaces(mesh, std::vector{FaceFacing(mesh, {0, 0, 1})});
	Inset inset(mesh, {});
	inset.Set({8.0, 4.0, true, false});
	for (const auto v : inset.Mesh().FaceVertices(SelectedFaces(inset.Mesh())[0]))
	{
		const auto at = inset.Mesh().Position(v) - Vector3d(1000000.0, -1000000.0, 1000000.0);
		EXPECT_TRUE(std::abs(at.x - 8.0) < 1.0e-6 || std::abs(at.x - 56.0) < 1.0e-6);
		EXPECT_NEAR(at.z, 68.0, 1.0e-6);
	}
	Extrusion extrusion(mesh, Extrusion::Kind::Region);
	extrusion.Push(3.0, true);
	EXPECT_NEAR(Volume(mesh) + 64.0 * 64.0 * 3.0, Volume(extrusion.Mesh()), 40.0);
}
