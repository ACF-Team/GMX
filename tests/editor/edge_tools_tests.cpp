#include "editor/edge_tools.h"
#include "editor/face_cuts.h"
#include "editor/knife.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <random>

using namespace gmx::editor;
using gmx::math::Vector3d;
using hammermesh::Float2;
using hammermesh::MeshData;

namespace
{
	constexpr auto None = EditMesh::None;
	using Index = std::uint32_t;

	/// Uvs come from where a corner is, another way for each material. Faces keep their material, so what's right can be
	/// worked out again after anything that leaves the texture where it is
	Float2 UvOf(Index material, const Vector3d& p)
	{
		const double k = material + 1.0;
		return {static_cast<float>(p.x * 2.0 + p.y * k - p.z + k * 16.0), static_cast<float>(p.z * 3.0 - p.y + p.x * 0.25 * k)};
	}

	MeshData Make(const std::vector<Vector3d>& points, const std::vector<std::vector<Index>>& faces, bool materials = true)
	{
		MeshData mesh;
		for (const auto& p : points)
			mesh.positions.push_back({p.x, p.y, p.z});
		for (const auto& face : faces)
		{
			const auto f = mesh.FaceCount();
			mesh.faceFirst.push_back(mesh.CornerCount());
			mesh.faceSize.push_back(static_cast<Index>(face.size()));
			mesh.faceMaterials.push_back(materials ? f : 0);
			if (materials || !f)
				mesh.materials.push_back("m" + std::to_string(f));
			for (auto v : face)
			{
				mesh.cornerVerts.push_back(v);
				mesh.uvs.push_back(UvOf(mesh.faceMaterials[f], points[v]));
			}
		}
		hammermesh::RebuildEdges(mesh);
		return mesh;
	}

	/// Vertex number's bits are x, y and z
	MeshData Cube(const Vector3d& at = {}, double size = 64.0)
	{
		std::vector<Vector3d> points;
		for (int i = 0; i < 8; ++i)
			points.push_back(at + Vector3d((i & 1) * size, (i >> 1 & 1) * size, (i >> 2) * size));
		return Make(points, {{0, 1, 3, 2}, {4, 6, 7, 5}, {0, 4, 5, 1}, {2, 3, 7, 6}, {0, 2, 6, 4}, {1, 5, 7, 3}});
	}

	/// Squares facing up with one material, vertex x + y * (width + 1), face x + y * width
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
		return Make(points, faces, false);
	}

	/// Three squares on one edge, 0 to 1
	MeshData Fin()
	{
		return Make({{0, 0, 0}, {0, 0, 16}, {16, 0, 0}, {16, 0, 16}, {-16, 0, 0}, {-16, 0, 16}, {0, 16, 0}, {0, 16, 16}},
			{{0, 1, 3, 2}, {1, 0, 4, 5}, {0, 1, 7, 6}});
	}

	Index EdgeAt(const EditMesh& mesh, const Vector3d& a, const Vector3d& b)
	{
		for (auto e : mesh.Edges())
		{
			const auto p = mesh.Position(mesh.EdgeVertex(e, 0)), q = mesh.Position(mesh.EdgeVertex(e, 1));
			if ((Distance(p, a) < 1e-6 && Distance(q, b) < 1e-6) || (Distance(p, b) < 1e-6 && Distance(q, a) < 1e-6))
				return e;
		}
		return None;
	}
	Index VertexAt(const EditMesh& mesh, const Vector3d& a)
	{
		for (auto v : mesh.Vertices())
		{
			if (Distance(mesh.Position(v), a) < 1e-6)
				return v;
		}
		return None;
	}

	/// The texture everywhere where it was
	void ExpectUvs(const EditMesh& mesh, const char* what, double off = 0.02)
	{
		for (auto f : mesh.Faces())
		{
			for (auto l : mesh.FaceLoops(f))
			{
				const auto uv = mesh.Uv(l), right = UvOf(mesh.Material(f), mesh.Position(mesh.LoopVertex(l)));
				if (std::hypot(uv.u - right.u, uv.v - right.v) > off)
				{
					ADD_FAILURE() << what << ": face " << f << " has " << uv.u << " " << uv.v << " for " << right.u << " " << right.v;
					return;
				}
			}
		}
	}

	bool Closed(const EditMesh& mesh)
	{
		return std::ranges::all_of(mesh.Edges(), [&](Index e) { return mesh.IsContinuous(e); });
	}

	double Volume(const EditMesh& mesh)
	{
		double volume = 0.0;
		for (auto f : mesh.Faces())
			volume += Dot(mesh.FaceNormal(f), mesh.FaceCentre(f)) * mesh.FaceArea(f) / 3.0;
		return volume;
	}
	double Area(const EditMesh& mesh)
	{
		double area = 0.0;
		for (auto f : mesh.Faces())
			area += mesh.FaceArea(f);
		return area;
	}

	Indices All(const auto& range)
	{
		Indices all;
		for (auto i : range)
			all.push_back(i);
		return all;
	}
}

TEST(EdgeTools, LoopCutGoesRoundACube)
{
	auto mesh = EditMesh::From(Cube());
	const auto e = EdgeAt(mesh, {0, 0, 0}, {0, 0, 64});
	const auto ring = RingOf(mesh, e);
	EXPECT_TRUE(ring.Closed());
	EXPECT_EQ(ring.edges.size(), 4u);
	const auto lines = LinesAcross(mesh, ring, 3);
	ASSERT_EQ(lines.size(), 12u);
	for (const auto& [a, b] : lines)
		EXPECT_NEAR(a.z, b.z, 1e-9);
	const auto cut = CutRing(mesh, ring, 3);
	EXPECT_EQ(mesh.Check(), "");
	EXPECT_EQ(mesh.FaceCount(), 18u);
	EXPECT_EQ(cut.across.size(), 12u);
	EXPECT_EQ(cut.vertices.size(), 12u);
	EXPECT_TRUE(Closed(mesh));
	EXPECT_NEAR(Volume(mesh), 64.0 * 64 * 64, 1e-6);
	ExpectUvs(mesh, "loop cut");

	const auto slide = EdgeSlide::Of(mesh, cut.across);
	EXPECT_EQ(slide.runs, 3u);
	EXPECT_EQ(slide.vertices.size(), 12u);
	Moves::To(mesh, slide.At({.factor = 0.5}, 0)).Apply(mesh);
	EXPECT_EQ(mesh.Check(), "");
	ExpectUvs(mesh, "slide");
	EXPECT_NEAR(Volume(mesh), 64.0 * 64 * 64, 1e-6);
}

TEST(EdgeTools, LoopCutStopsAtTriangles)
{
	// a triangle, two quads and a hexagon in a row
	auto mesh = EditMesh::From(Make({{0, 0, 0}, {0, 16, 0}, {-16, 8, 0}, {16, 0, 0}, {16, 16, 0}, {32, 0, 0}, {32, 16, 0}, {40, 0, 0}, {48, 8, 0}, {40, 16, 0}},
		{{0, 2, 1}, {0, 1, 4, 3}, {3, 4, 6, 5}, {5, 6, 9, 8, 7}}));
	const auto e = EdgeAt(mesh, {16, 0, 0}, {16, 16, 0});
	const auto ring = RingOf(mesh, e);
	EXPECT_FALSE(ring.Closed());
	EXPECT_EQ(ring.edges.size(), 3u);
	const auto cut = CutRing(mesh, ring, 1);
	EXPECT_EQ(cut.across.size(), 2u);
	EXPECT_EQ(mesh.FaceCount(), 6u);
	EXPECT_EQ(mesh.Check(), "");
	ExpectUvs(mesh, "loop cut");
	// even: as far from one side as the active one
	const auto slide = EdgeSlide::Of(mesh, cut.across);
	ASSERT_EQ(slide.vertices.size(), 3u);
	Moves::To(mesh, slide.At({.factor = 0.5, .even = true}, 1)).Apply(mesh);
	for (const auto& vertex : slide.vertices)
		EXPECT_NEAR(std::abs(mesh.Position(vertex.vertex).y - 8.0), 4.0, 1e-6);
	ExpectUvs(mesh, "slide");
	EXPECT_EQ(mesh.Check(), "");
}

TEST(EdgeTools, SubdivideMakesQuadsAndTriangles)
{
	for (int cuts = 1; cuts <= 6; ++cuts)
	{
		auto mesh = EditMesh::From(Cube());
		Subdivide(mesh, All(mesh.Edges()), {.cuts = cuts});
		EXPECT_EQ(mesh.Check(), "");
		EXPECT_EQ(mesh.FaceCount(), 6u * (cuts + 1) * (cuts + 1));
		EXPECT_TRUE(Closed(mesh));
		EXPECT_NEAR(Volume(mesh), 64.0 * 64 * 64, 1e-6);
		ExpectUvs(mesh, "subdivide");
		auto triangle = EditMesh::From(Make({{0, 0, 0}, {0, 32, 0}, {32, 0, 0}}, {{0, 1, 2}}));
		Subdivide(triangle, All(triangle.Edges()), {.cuts = cuts});
		EXPECT_EQ(triangle.FaceCount(), Index(cuts + 1) * (cuts + 1));
		EXPECT_NEAR(Area(triangle), 512.0, 1e-6);
		EXPECT_EQ(triangle.Check(), "");
		ExpectUvs(triangle, "triangle");
	}
	// rounder
	auto mesh = EditMesh::From(Cube({-32, -32, -32}));
	Subdivide(mesh, All(mesh.Edges()), {.cuts = 3, .smoothness = 1.0});
	EXPECT_TRUE(Closed(mesh));
	EXPECT_GT(Volume(mesh), 64.0 * 64 * 64 * 1.3);
}

TEST(EdgeTools, SubdividePartsOfAQuad)
{
	using Corner = Subdivision::Corner;
	for (int cuts = 1; cuts <= 7; ++cuts)
	{
		for (int which = 1; which < 16; ++which)
		{
			for (const auto corner : {Corner::InnerVertex, Corner::Path, Corner::StraightCut, Corner::Fan})
			{
				for (const bool ngons : {false, true})
				{
					auto mesh = EditMesh::From(Grid(1, 1));
					Indices edges;
					int side = 0;
					for (auto e : mesh.FaceEdges(0))
					{
						if (which >> side++ & 1)
							edges.push_back(e);
					}
					const auto made = Subdivide(mesh, edges, {.cuts = cuts, .ngons = ngons, .corner = corner});
					EXPECT_EQ(mesh.Check(), "");
					EXPECT_NEAR(Area(mesh), 256.0, 1e-6) << cuts << " " << which;
					EXPECT_EQ(mesh.EdgeCount() - made.across.size(), 4 + edges.size() * cuts);
					for (auto e : made.across)
						EXPECT_TRUE(mesh.IsContinuous(e)) << cuts << " " << which;
					for (auto f : mesh.Faces())
						EXPECT_TRUE(ngons || mesh.FaceSize(f) <= 4) << cuts << " " << which;
					ExpectUvs(mesh, "quad");
				}
			}
		}
	}
}

TEST(EdgeTools, ConnectsAcrossFaces)
{
	auto mesh = EditMesh::From(Grid(4, 3));
	const auto cut = ConnectPath(mesh, VertexAt(mesh, {0, 0, 0}), VertexAt(mesh, {64, 48, 0}));
	EXPECT_EQ(cut.size(), 6u);
	EXPECT_EQ(mesh.Check(), "");
	EXPECT_NEAR(Area(mesh), 64.0 * 48.0, 1e-6);
	ExpectUvs(mesh, "connect");
	double length = 0.0;
	for (auto e : cut)
		length += Distance(mesh.Position(mesh.EdgeVertex(e, 0)), mesh.Position(mesh.EdgeVertex(e, 1)));
	EXPECT_NEAR(length, 80.0, 1e-6);

	// over an edge of a cube
	auto cube = EditMesh::From(Cube());
	EXPECT_EQ(ConnectPath(cube, 0, 7).size(), 1u);
	EXPECT_EQ(cube.Check(), "");
	EXPECT_TRUE(Closed(cube));
	ExpectUvs(cube, "cube");
	// two that share a face, and two that have an edge
	EXPECT_EQ(ConnectInFaces(cube, std::array<Index, 2>{1, 2}).size(), 1u);
	EXPECT_TRUE(ConnectInFaces(cube, std::array<Index, 2>{0, 1}).empty());
	EXPECT_EQ(cube.Check(), "");
}

TEST(EdgeTools, DissolveLimitedUndoesSubdivide)
{
	auto mesh = EditMesh::From(Cube());
	Subdivide(mesh, All(mesh.Edges()), {.cuts = 5});
	DissolveLimited(mesh, All(mesh.Faces()), {.angle = 0.1});
	EXPECT_EQ(mesh.Check(), "");
	EXPECT_EQ(mesh.FaceCount(), 6u);
	EXPECT_EQ(mesh.VertexCount(), 8u);
	ExpectUvs(mesh, "dissolve");

	// a wall with a window can't be one face
	auto wall = EditMesh::From(Grid(5, 5));
	wall.Remove({{}, {}, {12}}, EditMesh::Removal::Faces);
	const double area = Area(wall);
	DissolveLimited(wall, All(wall.Faces()), {.angle = 0.1});
	EXPECT_EQ(wall.Check(), "");
	EXPECT_LT(wall.FaceCount(), 5u);
	EXPECT_NEAR(Area(wall), area, 1e-6);
}

TEST(EdgeTools, DissolveEdgesTakesALoopOut)
{
	auto mesh = EditMesh::From(Cube());
	const auto cut = CutRing(mesh, RingOf(mesh, 0), 2);
	DissolveEdges(mesh, cut.across, true);
	EXPECT_EQ(mesh.Check(), "");
	EXPECT_EQ(mesh.FaceCount(), 6u);
	EXPECT_EQ(mesh.VertexCount(), 8u);
	ExpectUvs(mesh, "dissolve");
}

TEST(EdgeTools, RipOpensWhereItsPulled)
{
	auto mesh = EditMesh::From(Grid(4, 4));
	const auto a = EdgeAt(mesh, {16, 32, 0}, {32, 32, 0}), b = EdgeAt(mesh, {32, 32, 0}, {48, 32, 0});
	const auto pulled = Rip(mesh, std::array{a, b}, {}, [](const Vector3d& at) { return Distance(at, {32, 60, 0}); });
	EXPECT_EQ(mesh.Check(), "");
	EXPECT_EQ(pulled.edges.size(), 2u);
	EXPECT_EQ(pulled.vertices.size(), 3u);
	for (auto e : pulled.edges)
	{
		ASSERT_TRUE(mesh.IsBoundary(e));
		EXPECT_GT(mesh.FaceCentre(mesh.LoopFace(mesh.EdgeLoop(e))).y, 32.0);
	}
	auto corner = EditMesh::From(Grid(4, 4));
	const auto one = Rip(corner, {}, std::array{VertexAt(corner, {32, 32, 0})}, [](const Vector3d& at) { return Distance(at, {60, 33, 0}); });
	ASSERT_EQ(one.vertices.size(), 1u);
	EXPECT_EQ(corner.VertexFaceCount(one.vertices[0]), 2u);
	EXPECT_EQ(corner.Check(), "");
}

TEST(EdgeTools, RotatesAnEdgeAndBack)
{
	auto mesh = EditMesh::From(Grid(2, 1));
	auto e = EdgeAt(mesh, {16, 0, 0}, {16, 16, 0});
	for (int i = 0; i < 6; ++i)
	{
		e = RotateEdge(mesh, e, false);
		ASSERT_NE(e, None) << i;
		EXPECT_EQ(mesh.Check(), "");
		EXPECT_NEAR(Area(mesh), 512.0, 1e-6);
	}
	const auto to = mesh.Position(mesh.EdgeVertex(e, 0));
	EXPECT_NEAR(to.x, 16.0, 1e-9);
	ExpectUvs(mesh, "rotate");
}

TEST(EdgeTools, CutsThatCrossAreJoined)
{
	auto mesh = EditMesh::From(Grid(1, 1));
	const auto side = [&](const Vector3d& a, const Vector3d& b) { return MeshPlace::Edge(mesh, EdgeAt(mesh, a, b), 0.5); };
	const auto left = side({0, 0, 0}, {0, 16, 0}), right = side({16, 0, 0}, {16, 16, 0}), low = side({0, 0, 0}, {16, 0, 0}), high = side({0, 16, 0}, {16, 16, 0});
	const std::array cuts{FaceCut{0, left, right}, FaceCut{0, low, high}};
	EXPECT_EQ(CutFaces(mesh, cuts).size(), 4u);
	EXPECT_EQ(mesh.FaceCount(), 4u);
	EXPECT_EQ(mesh.Check(), "");
	ExpectUvs(mesh, "cross");
	// one that ends inside goes, a closed one inside stays
	auto inside = EditMesh::From(Grid(1, 1));
	const auto at = [](double x, double y) { return MeshPlace{MeshPlace::On::Face, 0, 0.0, {x, y, 0}}; };
	EXPECT_TRUE(CutFaces(inside, std::array{FaceCut{0, MeshPlace::Vertex(inside, 0), at(5, 5)}}).empty());
	EXPECT_EQ(inside.VertexCount(), 4u);
	EXPECT_EQ(CutFaces(inside, std::array{FaceCut{0, at(4, 4), at(4, 12)}, FaceCut{0, at(4, 12), at(12, 4)}, FaceCut{0, at(12, 4), at(4, 4)}}).size(), 3u);
	EXPECT_EQ(inside.Check(), "");
	EXPECT_NEAR(Area(inside), 256.0, 1e-6);
	ExpectUvs(inside, "inside");
}

TEST(EdgeTools, ExtractsPartsWithWhatTheyHad)
{
	const auto cube = Cube();
	const auto part = Extract(cube, {{}, {}, {1, 4}});
	EXPECT_EQ(part.FaceCount(), 2u);
	EXPECT_EQ(part.VertexCount(), 6u);
	EXPECT_EQ(part.EdgeCount(), 7u);
	ASSERT_EQ(part.materials.size(), 2u);
	EXPECT_EQ(part.materials[part.Material(0)], "m1");
	EXPECT_EQ(part.materials[part.Material(1)], "m4");
	EXPECT_EQ(EditMesh::From(part).Check(), "");
}

namespace
{
	/// A mesh to try things on: closed, open, with fins, holes and faces of all sizes
	struct Subject
	{
		EditMesh mesh;
		bool closed = false;
	};

	Subject RandomMesh(std::mt19937& engine)
	{
		Subject subject;
		const int kind = engine() % 5;
		const double far = engine() % 3 ? 0.0 : 4096.0;
		subject.mesh = EditMesh::From(kind == 0 ? Fin() : kind == 1 ? Grid(1 + engine() % 4, 1 + engine() % 4) : Cube({far, 0, -far}));
		subject.closed = kind >= 2;
		auto some = [&](const Indices& all, Index of) {
			Indices some;
			std::ranges::copy_if(all, std::back_inserter(some), [&](Index) { return engine() % of == 0; });
			return some;
		};
		if (engine() % 2)
			Subdivide(subject.mesh, some(All(subject.mesh.Edges()), 1 + engine() % 3), {.cuts = 1 + int(engine() % 2), .ngons = engine() % 2 == 0});
		if (engine() % 3 == 0)
		{
			auto flat = some(All(subject.mesh.Edges()), 3);
			std::erase_if(flat, [&](Index e) { return std::abs(subject.mesh.EdgeFaceAngle(e).value_or(1.0)) > 1e-6; });
			DissolveEdges(subject.mesh, flat, engine() % 2);
		}
		if (engine() % 3 == 0)
		{
			subject.mesh.Remove({{}, {}, some(All(subject.mesh.Faces()), 6)}, EditMesh::Removal::Faces);
			subject.closed = false;
		}
		return subject;
	}
}

TEST(EdgeTools, AnythingOnRandomMeshes)
{
	std::mt19937 engine(11);
	std::uniform_real_distribution<double> part(0.0, 1.0);
	for (int round = 0; round < 6000; ++round)
	{
		auto [mesh, closed] = RandomMesh(engine);
		ASSERT_EQ(mesh.Check(), "") << round;
		const bool wasClosed = closed && Closed(mesh);
		const auto edges = All(mesh.Edges()), vertices = All(mesh.Vertices()), faces = All(mesh.Faces());
		if (faces.empty())
			continue;
		auto pick = [&](const Indices& all) { return all[engine() % all.size()]; };
		auto some = [&](const Indices& all) {
			const auto of = 1 + engine() % 6;
			Indices some;
			std::ranges::copy_if(all, std::back_inserter(some), [&](Index) { return engine() % of == 0; });
			return some;
		};
		const double area = Area(mesh);
		// what stays: closed, the area, the texture
		bool keepsClosed = true, keepsArea = true, keepsUvs = true;
		const int tool = engine() % 12;
		switch (tool)
		{
		case 0:
		{
			const auto cut = CutRing(mesh, RingOf(mesh, pick(edges)), 1 + engine() % 4);
			ASSERT_EQ(mesh.Check(), "") << round;
			const auto slide = EdgeSlide::Of(mesh, cut.across);
			const SlideHow how{part(engine) * 2.0 - 1.0, engine() % 2 == 0, engine() % 2 == 0, true, 0};
			const auto moves = Moves::To(mesh, slide.At(how, engine() % 4));
			// not where it goes off a face's plane
			for (const auto& [v, to] : moves.positions)
			{
				for (const auto f : mesh.VertexFaces(v))
					keepsUvs = keepsUvs && std::abs(Dot(to - mesh.Position(v), mesh.FaceNormal(f))) < 1e-6;
			}
			moves.Apply(mesh);
			// far enough to fold over a dent
			keepsArea = false;
			break;
		}
		case 1:
		{
			const auto slide = EdgeSlide::Of(mesh, some(edges));
			Moves::To(mesh, slide.At({part(engine) * 2.0 - 1.0, engine() % 2 == 0, engine() % 2 == 0, engine() % 2 == 0, 0}, engine() % 4)).Apply(mesh);
			keepsArea = keepsUvs = false;
			break;
		}
		case 2:
		{
			auto slide = VertexSlide::Of(mesh, some(vertices));
			slide.Pick({part(engine) - 0.5, part(engine) - 0.5, part(engine) - 0.5});
			Moves::To(mesh, slide.At({part(engine), engine() % 2 == 0, engine() % 2 == 0, true, 0}, engine() % 4)).Apply(mesh);
			keepsArea = keepsUvs = false;
			break;
		}
		case 3:
			Subdivide(mesh, some(edges), {.cuts = 1 + int(engine() % 5), .ngons = engine() % 2 == 0, .corner = static_cast<Subdivision::Corner>(engine() % 4)});
			break;
		case 4:
			ConnectPath(mesh, pick(vertices), pick(vertices));
			break;
		case 5:
			ConnectInFaces(mesh, some(vertices));
			break;
		case 6:
			DissolveVertices(mesh, some(vertices));
			keepsArea = keepsClosed = keepsUvs = false;
			break;
		case 7:
			DissolveEdges(mesh, some(edges), engine() % 2);
			keepsArea = keepsUvs = keepsClosed = false;
			break;
		case 8:
			DissolveLimited(mesh, some(faces), {.angle = part(engine) * 0.2, .boundaries = engine() % 4 == 0});
			keepsArea = keepsClosed = false;
			break;
		case 9:
			if (engine() % 2)
				Collapse(mesh, some(edges));
			else
				Merge(mesh, some(vertices), mesh.FaceCentre(pick(faces)));
			keepsArea = keepsUvs = keepsClosed = false;
			break;
		case 10:
		{
			const auto towards = mesh.FaceCentre(pick(faces));
			const auto count = mesh.FaceCount();
			Rip(mesh, engine() % 2 ? some(edges) : Indices(), some(vertices), [&](const Vector3d& at) { return Distance(at, towards); });
			EXPECT_EQ(mesh.FaceCount(), count);
			keepsClosed = false;
			break;
		}
		default:
			for (const auto e : some(edges))
				RotateEdge(mesh, e, engine() % 2);
			keepsArea = keepsUvs = false;
			keepsClosed = true;
			break;
		}
		ASSERT_EQ(mesh.Check(), "") << round << " tool " << tool;
		if (keepsArea)
			ASSERT_NEAR(Area(mesh), area, area * 1e-6) << round << " tool " << tool;
		if (keepsClosed && wasClosed)
			ASSERT_TRUE(Closed(mesh)) << round << " tool " << tool;
		if (keepsUvs)
		{
			ExpectUvs(mesh, ("round " + std::to_string(round) + " tool " + std::to_string(tool)).c_str(), 0.1);
			ASSERT_FALSE(HasFailure()) << round << " tool " << tool;
		}
	}
}

TEST(EdgeTools, KnifeOnRandomMeshes)
{
	std::mt19937 engine(4);
	std::uniform_real_distribution<double> part(0.0, 1.0);
	std::size_t cut = 0;
	for (int round = 0; round < 3000; ++round)
	{
		auto [mesh, closed] = RandomMesh(engine);
		if (!mesh.FaceCount())
			continue;
		const auto data = mesh.To();
		mesh = EditMesh::From(data);
		const bool wasClosed = closed && Closed(mesh);
		const double area = Area(mesh);
		const MeshTree tree(data);
		const auto middle = tree.Bounds().Centre();
		const Vector3d away(part(engine) - 0.5, part(engine) - 0.5, part(engine) - 0.5);
		const Eye eye = engine() % 2 ? Eye{middle + gmx::math::Normalized(away) * 500.0, false} : Eye{engine() % 3 ? gmx::math::Normalized(away) : Vector3d(0, 0, -1), true};
		const auto vertices = All(mesh.Vertices()), edges = All(mesh.Edges()), faces = All(mesh.Faces());
		auto place = [&]() -> MeshPlace {
			switch (engine() % 4)
			{
			case 0:
				return MeshPlace::Vertex(mesh, vertices[engine() % vertices.size()]);
			case 1:
				return MeshPlace::Edge(mesh, edges[engine() % edges.size()], engine() % 2 ? 0.5 : part(engine));
			case 2:
			{
				const auto f = faces[engine() % faces.size()];
				const auto at = gmx::math::Lerp(mesh.FaceCentre(f), mesh.Position(mesh.LoopVertex(mesh.FaceLoop(f))), part(engine) * 0.5);
				return FlatFace(mesh, f).Inside(at) ? MeshPlace{MeshPlace::On::Face, f, 0.0, at} : MeshPlace{MeshPlace::On::Nothing, None, 0.0, at};
			}
			default:
				return {MeshPlace::On::Nothing, None, 0.0, middle + Vector3d(part(engine) - 0.5, part(engine) - 0.5, part(engine) - 0.5) * 200.0};
			}
		};
		std::vector<FaceCut> cuts;
		auto from = place();
		for (auto lines = 1 + engine() % 5; lines; --lines)
		{
			const auto to = place();
			const auto some = CutsAlong(mesh, tree, data, {from, to, eye, engine() % 2 == 0, [](const Vector3d&) { return 0.01; }});
			cuts.insert(cuts.end(), some.begin(), some.end());
			from = engine() % 4 ? to : place();
		}
		cut += !CutFaces(mesh, cuts).empty();
		ASSERT_EQ(mesh.Check(), "") << round;
		ASSERT_NEAR(Area(mesh), area, area * 1e-6) << round;
		if (wasClosed)
			ASSERT_TRUE(Closed(mesh)) << round;
		ExpectUvs(mesh, "knife", 0.1);
		ASSERT_FALSE(HasFailure()) << round;
	}
	EXPECT_GT(cut, 1500u);
}
