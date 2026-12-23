#include "editor/mesh_tree.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <random>
#include <set>

using namespace gmx::editor;
using gmx::math::Vector3d;
using hammermesh::Double3;
using hammermesh::MeshData;

namespace
{
	using Numbers = std::vector<std::uint32_t>;

	Vector3d At(const MeshData& mesh, std::uint32_t v)
	{
		const auto& p = mesh.positions[v];
		return {p.x, p.y, p.z};
	}

	void AddFace(MeshData& mesh, const std::vector<Vector3d>& points)
	{
		mesh.faceFirst.push_back(mesh.CornerCount());
		mesh.faceSize.push_back(static_cast<std::uint32_t>(points.size()));
		for (const auto& p : points)
		{
			mesh.cornerVerts.push_back(mesh.VertexCount());
			mesh.positions.push_back({p.x, p.y, p.z});
		}
	}

	class Random
	{
	public:
		explicit Random(unsigned seed) : engine_(seed) {}

		double Between(double low, double high) { return std::uniform_real_distribution(low, high)(engine_); }
		int Below(int count) { return std::uniform_int_distribution(0, count - 1)(engine_); }
		Vector3d In(double size) { return {Between(-size, size), Between(-size, size), Between(-size, size)}; }

	private:
		std::mt19937 engine_;
	};

	// Triangles, quads and larger polygons of every size, some without area, some twice, with loose edges and vertices
	MeshData Soup(Random& random, int faces, const Vector3d& origin)
	{
		MeshData mesh;
		std::vector<Vector3d> last;
		for (int f = 0; f < faces; ++f)
		{
			if (f % 17 == 16)
			{
				AddFace(mesh, last);
				continue;
			}
			const auto centre = origin + random.In(1000);
			const double size = std::exp(random.Between(0, 6));
			const auto u = random.In(size), v = random.In(size);
			const int kind = random.Below(10);
			std::vector<Vector3d> points;
			if (kind == 0)
				points = {centre, centre, centre + u};
			else if (kind == 1)
				points = {centre, centre + u, centre + u * 2.0};
			else if (kind == 2)
				points = {centre, centre + v};
			else
			{
				const int corners = kind < 7 ? 3 : 3 + random.Below(6);
				for (int i = 0; i < corners; ++i)
				{
					const double angle = -6.283185307 * i / corners, out = corners > 4 ? random.Between(0.3, 1.0) : 1.0;
					points.push_back(centre + u * (std::cos(angle) * out) + v * (std::sin(angle) * out));
				}
			}
			AddFace(mesh, points);
			last = points;
		}
		hammermesh::RebuildEdges(mesh);
		for (int i = 0; i < 20; ++i)
		{
			const auto a = mesh.VertexCount();
			for (int k = 0; k < 3; ++k)
			{
				const auto p = origin + random.In(1000);
				mesh.positions.push_back({p.x, p.y, p.z});
			}
			mesh.edges.push_back({a, a + 1});
		}
		return mesh;
	}

	// A square of quads with hills
	MeshData Ground(int side, double spacing)
	{
		MeshData mesh;
		std::vector<Double3> positions;
		for (int y = 0; y <= side; ++y)
		{
			for (int x = 0; x <= side; ++x)
				positions.push_back({x * spacing, y * spacing, 20.0 * std::sin(x * 0.1) * std::cos(y * 0.07)});
		}
		mesh.positions.assign(positions);
		Numbers first, size, corners;
		for (int y = 0; y < side; ++y)
		{
			for (int x = 0; x < side; ++x)
			{
				const std::uint32_t v = y * (side + 1) + x;
				first.push_back(static_cast<std::uint32_t>(corners.size()));
				size.push_back(4);
				corners.insert(corners.end(), {v, v + side + 1, v + side + 2, v + 1});
			}
		}
		mesh.faceFirst.assign(first);
		mesh.faceSize.assign(size);
		mesh.cornerVerts.assign(corners);
		hammermesh::RebuildEdges(mesh);
		return mesh;
	}

	std::vector<std::vector<Vector3d>> TrianglesOf(const MeshData& mesh, std::uint32_t f)
	{
		std::vector<std::vector<Vector3d>> triangles;
		if (mesh.FaceSize(f) < 3)
		{
			auto& points = triangles.emplace_back();
			for (std::uint32_t k = 0; k < mesh.FaceSize(f); ++k)
				points.push_back(At(mesh, mesh.cornerVerts[mesh.FaceStart(f) + k]));
			return triangles;
		}
		const auto origin = At(mesh, mesh.cornerVerts[mesh.FaceStart(f)]);
		std::vector<Vector3d> points;
		for (std::uint32_t k = 0; k < mesh.FaceSize(f); ++k)
			points.push_back(At(mesh, mesh.cornerVerts[mesh.FaceStart(f) + k]) - origin);
		Numbers corners;
		hammermesh::TriangulatePolygon(mesh.FaceSize(f), [&](std::uint32_t k) { return &points[k].x; }, corners);
		for (std::size_t i = 0; i < corners.size(); i += 3)
			triangles.push_back({points[corners[i]] + origin, points[corners[i + 1]] + origin, points[corners[i + 2]] + origin});
		return triangles;
	}

	// all of them looked at, by another way of meeting a triangle
	std::optional<std::pair<double, std::uint32_t>> Nearest(const std::vector<std::vector<std::vector<Vector3d>>>& faces, const Ray& ray)
	{
		std::optional<std::pair<double, std::uint32_t>> best;
		for (std::uint32_t f = 0; f < faces.size(); ++f)
		{
			for (const auto& t : faces[f])
			{
				if (t.size() < 3)
					continue;
				const auto ab = t[1] - t[0], ac = t[2] - t[0], p = Cross(ray.along, ac), from = ray.from - t[0], q = Cross(from, ab);
				const double turn = Dot(ab, p);
				if (std::abs(turn) < 1e-12 * Length(ab) * Length(ac) * Length(ray.along))
					continue;
				const double u = Dot(from, p) / turn, v = Dot(ray.along, q) / turn, along = Dot(ac, q) / turn;
				if (u >= 0.0 && v >= 0.0 && u + v <= 1.0 && along >= 0.0 && along <= ray.most && (!best || along < best->first))
					best = {along, f};
			}
		}
		return best;
	}

	Region RandomRegion(Random& random, const Vector3d& origin)
	{
		const auto centre = origin + random.In(800);
		if (random.Below(3) == 0)
		{
			const auto half = Vector3d{random.Between(0, 400), random.Between(0, 400), random.Between(0, 400)};
			return Region(Box{centre - half, centre + half});
		}
		// a rectangle on screen
		const auto eye = origin + random.In(3000);
		auto ahead = gmx::math::Normalized(centre - eye);
		auto side = gmx::math::Normalized(Cross(ahead, {0.1, 0.2, 1.0})), up = Cross(side, ahead);
		side *= random.Between(0.001, 0.5);
		up *= random.Between(0.001, 0.5);
		if (random.Below(2))
			return Region(std::array<Ray, 4>{Ray{eye, ahead - side - up}, {eye, ahead + side - up}, {eye, ahead + side + up}, {eye, ahead - side + up}},
				random.Below(2) ? 2500.0 : Box::Infinity);
		side *= 600.0;
		up *= 600.0;
		return Region(std::array<Ray, 4>{Ray{eye - side - up, ahead}, {eye + side - up, ahead}, {eye + side + up, ahead}, {eye - side + up, ahead}});
	}
}

TEST(EditorMeshTree, RaysAreAsLookingAtAllFaces)
{
	Random random(1);
	for (const Vector3d origin : {Vector3d{}, Vector3d{2147483648.0, -2147483648.0, 1048576.0}})
	{
		const auto mesh = Soup(random, 6000, origin);
		const MeshTree tree(mesh);
		std::vector<std::vector<std::vector<Vector3d>>> faces;
		for (std::uint32_t f = 0; f < mesh.FaceCount(); ++f)
			faces.push_back(TrianglesOf(mesh, f));
		int hits = 0;
		for (int i = 0; i < 1500; ++i)
		{
			Ray ray{origin + random.In(2500), {}};
			ray.along = origin + random.In(900) - ray.from;
			if (i % 3 == 0)
				ray.along = gmx::math::Normalized(ray.along) * random.Between(0.01, 50);
			if (i % 5 == 0)
				ray.along = {0, 0, i % 2 ? 1.0 : -1.0};
			if (i % 7 == 0)
				ray.most = random.Between(0.0, 1.0);
			const auto hit = tree.Cast(ray);
			const auto expected = Nearest(faces, ray);
			ASSERT_EQ(hit.has_value(), expected.has_value()) << i;
			if (!hit)
				continue;
			++hits;
			ASSERT_NEAR((hit->along - expected->first) * Length(ray.along), 0.0, origin.x ? 1e-4 : 1e-7) << i;
			// the lowest of those in the same place
			if (hit->face != expected->second)
			{
				ASSERT_LT(hit->face, expected->second);
			}
			ASSERT_NEAR(Length(hit->normal), 1.0, 1e-9);
			ASSERT_EQ(hit->back, Dot(hit->normal, ray.along) > 0.0) << i;
		}
		EXPECT_GT(hits, 300);
	}
}

TEST(EditorMeshTree, RaysDontSlipBetweenFaces)
{
	const auto mesh = Ground(60, 16.0);
	const MeshTree tree(mesh);
	Random random(2);
	for (int i = 0; i < 20000; ++i)
	{
		// at vertices, along edges and across cells
		const double x = random.Below(57) + 1, y = random.Below(57) + 1, off = i % 3 ? random.Between(0, 1) : 0.0;
		const Vector3d at{(x + (i % 3 == 1 ? off : 0.0)) * 16.0, (y + (i % 3 == 2 ? off : 0.0)) * 16.0, 0.0};
		const auto from = at + Vector3d{random.Between(-50, 50), random.Between(-50, 50), 500.0};
		ASSERT_TRUE(tree.Cast({from, at - from, 2.0}));
		ASSERT_TRUE(tree.Cast({{at.x, at.y, 500.0}, {0, 0, -1}}));
	}
}

TEST(EditorMeshTree, AHitHasItsCornerAndEdge)
{
	const auto mesh = Ground(4, 100.0);
	const MeshTree tree(mesh);
	const auto hit = tree.Cast({{190, 140, 1000}, {0, 0, -1}});
	ASSERT_TRUE(hit);
	EXPECT_EQ(hit->face, 5u);
	EXPECT_FALSE(hit->back);
	EXPECT_GT(hit->normal.z, 0.9);
	EXPECT_EQ(At(mesh, hit->vertex).x, 200.0);
	EXPECT_EQ(At(mesh, hit->vertex).y, 100.0);
	EXPECT_EQ(mesh.cornerVerts[hit->corner], hit->vertex);
	const auto edge = mesh.edges[hit->edge];
	EXPECT_EQ(At(mesh, edge.a).x, 200.0);
	EXPECT_EQ(At(mesh, edge.b).x, 200.0);
	EXPECT_NEAR(hit->point.x, 190.0, 1e-9);
	// stretched, the edge below is nearer than the one beside
	EXPECT_EQ(At(mesh, mesh.edges[tree.Cast({{170, 140, 1000}, {0, 0, -1}}, {}, {10.0, 0.1, 1.0})->edge].b).y, 100.0);
	EXPECT_TRUE(tree.Cast({{190, 140, -1000}, {0, 0, 1}})->back);
	EXPECT_FALSE(tree.Cast({{190, 140, -1000}, {0, 0, 1}}, {nullptr, false}));
}

TEST(EditorMeshTree, RegionsAreAsLookingAtAll)
{
	Random random(3);
	for (const Vector3d origin : {Vector3d{}, Vector3d{-2147483648.0, 2147483648.0, 0.0}})
	{
		auto mesh = Soup(random, 2000, origin);
		for (int i = 0; i < 200; ++i)
		{
			mesh.SetFaceHidden(random.Below(mesh.FaceCount()), true);
			mesh.SetVertexHidden(random.Below(mesh.VertexCount()), true);
		}
		const MeshTree tree(mesh);
		std::size_t found = 0;
		for (int i = 0; i < 40; ++i)
		{
			const auto region = RandomRegion(random, origin);
			for (const bool whole : {false, true})
			{
				for (const bool all : {false, true})
				{
					Numbers faces, edges, vertices;
					std::set<std::uint32_t> ofShownFaces, vertexOfShown;
					for (std::uint32_t f = 0; f < mesh.FaceCount(); ++f)
					{
						if (!all && mesh.FaceHidden(f))
							continue;
						bool any = false, in = true;
						for (const auto& triangle : TrianglesOf(mesh, f))
						{
							any = any || region.Touches(triangle);
							in = in && std::ranges::all_of(triangle, [&](const Vector3d& p) { return region.Contains(p); });
						}
						if (whole ? in : any)
							faces.push_back(f);
						for (std::uint32_t c = mesh.FaceStart(f); c < mesh.FaceStart(f) + mesh.FaceSize(f); ++c)
						{
							ofShownFaces.insert(mesh.cornerEdges[c]);
							vertexOfShown.insert(mesh.cornerVerts[c]);
						}
					}
					for (std::uint32_t e = 0; e < mesh.EdgeCount(); ++e)
					{
						const auto [a, b] = mesh.edges[e];
						const bool loose = e >= mesh.EdgeCount() - 20;
						if ((!all && (mesh.VertexHidden(a) || mesh.VertexHidden(b))) || (!loose && !ofShownFaces.contains(e)))
							continue;
						if (whole ? region.Contains(At(mesh, a)) && region.Contains(At(mesh, b)) : region.Touches(At(mesh, a), At(mesh, b)))
							edges.push_back(e);
					}
					for (std::uint32_t v = 0; v < mesh.VertexCount(); ++v)
					{
						const bool loose = v >= mesh.VertexCount() - 60;
						if ((all || !mesh.VertexHidden(v)) && (loose || vertexOfShown.contains(v)) && region.Contains(At(mesh, v)))
							vertices.push_back(v);
					}
					const MeshChoice choice{whole, std::nullopt, {all ? nullptr : &mesh}};
					ASSERT_EQ(tree.Faces(region, choice), faces) << i;
					ASSERT_EQ(tree.Edges(region, choice), edges) << i;
					ASSERT_EQ(tree.Vertices(region, choice), vertices) << i;
					found += faces.size() + edges.size() + vertices.size();
				}
			}
		}
		EXPECT_GT(found, 1000u);
	}
}

TEST(EditorMeshTree, WhatsBehindFacesCanBeLeftOut)
{
	// a ball: what's seen is what has a face turned to the eye
	MeshData mesh;
	constexpr int Around = 48, Down = 24;
	for (int y = 0; y <= Down; ++y)
	{
		for (int x = 0; x < Around; ++x)
		{
			const double a = 6.283185307179586 * x / Around, b = 3.141592653589793 * y / Down;
			mesh.positions.push_back({100 * std::sin(b) * std::cos(a), 100 * std::sin(b) * std::sin(a), 100 * std::cos(b)});
		}
	}
	for (std::uint32_t y = 0; y < Down; ++y)
	{
		for (std::uint32_t x = 0; x < Around; ++x)
		{
			const auto next = (x + 1) % Around;
			mesh.faceFirst.push_back(mesh.CornerCount());
			mesh.faceSize.push_back(4);
			for (auto v : {y * Around + x, y * Around + next, (y + 1) * Around + next, (y + 1) * Around + x})
				mesh.cornerVerts.push_back(v);
		}
	}
	hammermesh::RebuildEdges(mesh);
	const MeshTree tree(mesh);
	const Region all(Box{{-200, -200, -200}, {200, 200, 200}});
	for (const Eye& eye : {Eye{{400, 130, 70}}, Eye{{0.3, -0.7, 0.5}, true}})
	{
		std::set<std::uint32_t> faces, vertices, edges;
		for (std::uint32_t f = 0; f < mesh.FaceCount(); ++f)
		{
			Vector3d normal;
			const auto first = At(mesh, mesh.cornerVerts[mesh.FaceStart(f)]);
			for (int k = 1; k + 1 < 4; ++k)
				normal += Cross(At(mesh, mesh.cornerVerts[mesh.FaceStart(f) + k + 1]) - first, At(mesh, mesh.cornerVerts[mesh.FaceStart(f) + k]) - first);
			EXPECT_GT(Dot(normal, first), 0.0);
			if (Dot(normal, eye.parallel ? eye.point : first - eye.point) >= 0.0)
				continue;
			faces.insert(f);
			for (int k = 0; k < 4; ++k)
			{
				vertices.insert(mesh.cornerVerts[mesh.FaceStart(f) + k]);
				edges.insert(mesh.cornerEdges[mesh.FaceStart(f) + k]);
			}
		}
		const MeshChoice choice{false, eye};
		EXPECT_EQ(tree.Faces(all, choice), Numbers(faces.begin(), faces.end()));
		EXPECT_EQ(tree.Edges(all, choice), Numbers(edges.begin(), edges.end()));
		// the poles are many vertices in one place, seen through each other's faces
		auto seen = tree.Vertices(all, choice);
		auto expected = Numbers(vertices.begin(), vertices.end());
		auto pole = [](std::uint32_t v) { return v < Around || v >= Around * Down; };
		std::erase_if(seen, pole);
		std::erase_if(expected, pole);
		EXPECT_EQ(seen, expected);
	}
}

TEST(EditorMeshTree, SpheresAreAsLookingAtAll)
{
	Random random(4);
	for (const Vector3d origin : {Vector3d{}, Vector3d{2147483648.0, 2147483648.0, -300.0}})
	{
		const auto mesh = Soup(random, 2000, origin);
		const MeshTree tree(mesh);
		for (int i = 0; i < 30; ++i)
		{
			const auto point = origin + random.In(1100);
			const double radius = random.Between(1, 400);
			const Vector3d scale = i % 2 ? Vector3d{1, 1, 1} : Vector3d{0.5, 2.0, 1.0};
			auto scaled = [&](const Vector3d& p) { return Vector3d{(p.x - point.x) * scale.x, (p.y - point.y) * scale.y, (p.z - point.z) * scale.z}; };
			Numbers vertices;
			for (std::uint32_t v = 0; v < mesh.VertexCount(); ++v)
			{
				if (LengthSqr(scaled(At(mesh, v))) <= radius * radius)
					vertices.push_back(v);
			}
			ASSERT_EQ(tree.VerticesNear(point, radius, {}, scale), vertices);
			const auto faces = tree.FacesNear(point, radius, {}, scale);
			ASSERT_TRUE(std::ranges::is_sorted(faces));
			const std::set<std::uint32_t> near(faces.begin(), faces.end());
			ASSERT_EQ(near.size(), faces.size());
			for (std::uint32_t f = 0; f < mesh.FaceCount(); ++f)
			{
				// places all over each face
				double least = 1e300;
				for (const auto& t : TrianglesOf(mesh, f))
				{
					for (int a = 0; a <= 12; ++a)
					{
						for (int b = 0; a + b <= 12; ++b)
						{
							const auto p = t.size() < 2 ? t[0] : t[0] + (t[1] - t[0]) * (a / 12.0) + (t.size() < 3 ? Vector3d{} : (t[2] - t[0]) * (b / 12.0));
							least = std::min(least, Length(scaled(p)));
						}
					}
				}
				if (least <= radius)
				{
					ASSERT_TRUE(near.contains(f)) << f;
				}
				else if (near.contains(f))
				{
					// not farther than the places are apart
					double wide = 0.0;
					for (const auto& t : TrianglesOf(mesh, f))
					{
						for (const auto& p : t)
							wide = std::max(wide, Length(scaled(p) - scaled(t[0])));
					}
					ASSERT_LE(least, radius + wide / 6.0) << f;
				}
			}
		}
	}
}

TEST(EditorMeshTree, FollowsMovedVertices)
{
	Random random(5);
	auto mesh = std::make_shared<MeshData>(Ground(300, 16.0));
	auto tree = TreeOf(*mesh);
	EXPECT_EQ(TreeOf(*mesh), tree);
	for (int i = 0; i < 30; ++i)
	{
		auto next = std::make_shared<MeshData>(*mesh);
		const Vector3d brush{random.Between(0, 4800), random.Between(0, 4800), 0};
		std::size_t moved = 0;
		for (auto v : tree->VerticesNear({brush.x, brush.y, 0}, 250.0))
		{
			auto p = next->positions[v];
			p.z += 40.0 * random.Between(0.5, 1.0);
			p.x += random.Between(-5, 5);
			next->positions.Set(v, p);
			++moved;
		}
		EXPECT_EQ(MadeTreeOf(*next) == nullptr, moved > 0);
		const auto after = TreeOf(*next);
		EXPECT_TRUE(after->Fits(*next));
		EXPECT_TRUE(tree->Fits(*mesh));
		const auto pieces = after->Boxes().Pieces().size();
		std::size_t shared = 0;
		for (std::size_t p = 0; p < pieces; ++p)
			shared += after->Shares(*tree, p);
		EXPECT_GT(shared, pieces / 2);
		const MeshTree fresh(*next);
		EXPECT_EQ(after->Bounds(), fresh.Bounds());
		for (int k = 0; k < 200; ++k)
		{
			const Vector3d from{random.Between(0, 4800), random.Between(0, 4800), 2000};
			const Ray ray{from, Vector3d{brush.x, brush.y, 0} + random.In(300) - from};
			const auto a = after->Cast(ray), b = fresh.Cast(ray);
			ASSERT_EQ(a.has_value(), b.has_value());
			if (a)
			{
				ASSERT_EQ(a->along, b->along);
				ASSERT_EQ(a->face, b->face);
			}
		}
		const auto region = Region(Box{brush - Vector3d{300, 200, 25}, brush + Vector3d{300, 200, 500}});
		ASSERT_EQ(after->Faces(region), fresh.Faces(region));
		ASSERT_EQ(after->Vertices(region), fresh.Vertices(region));
		mesh = next;
		tree = after;
	}
	// scattered ones and all of them
	for (const int step : {97, 1})
	{
		auto next = *mesh;
		for (std::uint32_t v = 0; v < next.VertexCount(); v += step)
		{
			auto p = next.positions[v];
			next.positions.Set(v, {p.x + 1000.0, p.y, p.z + random.Between(0, 100)});
		}
		const auto after = tree->Moved(next);
		ASSERT_TRUE(after);
		const MeshTree fresh(next);
		const Region region(Box{{1500, 1500, 0}, {3000, 2500, 60}});
		EXPECT_EQ(after->Faces(region), fresh.Faces(region));
	}
	// other faces need another tree
	auto cut = *mesh;
	cut.faceFirst.resize(cut.FaceCount() - 1);
	cut.faceSize.resize(cut.FaceCount());
	EXPECT_FALSE(tree->Moved(cut));
	EXPECT_TRUE(TreeOf(cut)->Fits(cut));
}

TEST(EditorMeshTree, PolygonsAreCutAgainWhenTheyMove)
{
	MeshData mesh;
	AddFace(mesh, {{0, 0, 0}, {0, 100, 0}, {100, 100, 0}, {100, 0, 0}});
	hammermesh::RebuildEdges(mesh);
	TreeOf(mesh);
	// a corner pulled in past the middle, for a face that isn't convex
	for (const Double3 corner : {Double3{100, 100, 0}, Double3{10, 10, 0}})
	{
		for (std::uint32_t v = 0; v < 4; ++v)
		{
			auto next = mesh;
			next.positions.Set(2, corner);
			const auto tree = TreeOf(next);
			EXPECT_EQ(tree->Cast({{60, 60, 10}, {0, 0, -1}}).has_value(), corner.x == 100);
			EXPECT_TRUE(tree->Cast({{5, 5, 10}, {0, 0, -1}}));
			EXPECT_TRUE(tree->Cast({{5, 80, 10}, {0, 0, -1}}).has_value() || corner.x != 100);
		}
	}
}

TEST(EditorMeshTree, TheSameWhateverTheThreads)
{
	const auto mesh = Ground(300, 16.0);
	const MeshTree one(mesh, Threads::One);
	for (int again = 0; again < 3; ++again)
	{
		const MeshTree many(mesh);
		ASSERT_EQ(one.Boxes().Pieces().size(), many.Boxes().Pieces().size());
		for (std::size_t p = 0; p < one.Boxes().Pieces().size(); ++p)
		{
			const auto &a = *one.Boxes().Pieces()[p], &b = *many.Boxes().Pieces()[p];
			ASSERT_EQ(a.items, b.items);
			ASSERT_EQ(a.nodes.size(), b.nodes.size());
			ASSERT_EQ(std::memcmp(a.nodes.data(), b.nodes.data(), a.nodes.size() * sizeof(a.nodes[0])), 0);
		}
	}
}

TEST(EditorMeshTree, OddMeshes)
{
	const Region region(Box{{-10, -10, -10}, {10, 10, 10}});
	const Ray ray{{0, 0, 5}, {0, 0, -1}};
	MeshData mesh;
	EXPECT_FALSE(TreeOf(mesh)->Cast(ray));
	EXPECT_TRUE(TreeOf(mesh)->Faces(region).empty());
	EXPECT_TRUE(TreeOf(mesh)->Bounds().Empty());
	EXPECT_EQ(TreeOf(mesh)->Against(region), Side::Out);

	// vertices alone
	mesh.positions.push_back({1, 2, 3});
	mesh.positions.push_back({100, 2, 3});
	EXPECT_EQ(TreeOf(mesh)->Vertices(region), Numbers{0});
	EXPECT_EQ(TreeOf(mesh)->Against(region), Side::Touches);

	// numbers that aren't places, and every face in the same one
	mesh = {};
	AddFace(mesh, {{std::nan(""), 0, 0}, {1, Box::Infinity, 0}, {5, 5, 0}});
	for (int i = 0; i < 3000; ++i)
		AddFace(mesh, {{-5, -5, 0}, {-5, 5, 0}, {5, 5, 0}});
	hammermesh::RebuildEdges(mesh);
	const auto tree = TreeOf(mesh);
	EXPECT_EQ(tree->Cast({{-3, 3, 5}, {0, 0, -1}})->face, 1u);
	EXPECT_EQ(tree->Faces(Region(Box{{-4, 3, -1}, {-3, 4, 1}})).size(), 3000u);
	EXPECT_FALSE(tree->Cast({{-3, 3, 5}, {0, 0, 0}}));
}
