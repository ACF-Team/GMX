#pragma once

#include "editor/face_tools.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <numbers>
#include <random>
#include <string>
#include <vector>

/// Meshes for tests of what changes them
namespace gmx::editor::makers
{
	using math::Vector3d;
	using Index = std::uint32_t;
	using Random = std::mt19937;

	inline double Between(Random& random, double low, double high) { return std::uniform_real_distribution<double>(low, high)(random); }
	inline int Whole(Random& random, int low, int high) { return std::uniform_int_distribution<int>(low, high)(random); }

	inline EditMesh Make(const std::vector<Vector3d>& points, const std::vector<std::vector<Index>>& faces)
	{
		hammermesh::MeshData data;
		data.materials = {"a", "b"};
		EditMesh mesh = EditMesh::From(data);
		for (const auto& point : points)
			mesh.AddVertex(point);
		for (const auto& face : faces)
			mesh.AddFace(face);
		return mesh;
	}

	/// Vertex number's bits are x, y and z
	inline EditMesh Cube(double size = 64.0, const Vector3d& at = {})
	{
		std::vector<Vector3d> points;
		for (int i = 0; i < 8; ++i)
			points.push_back(at + Vector3d((i & 1) * size, (i >> 1 & 1) * size, (i >> 2) * size));
		return Make(points, {{0, 1, 3, 2}, {4, 6, 7, 5}, {0, 4, 5, 1}, {2, 3, 7, 6}, {0, 2, 6, 4}, {1, 5, 7, 3}});
	}

	/// Squares facing up, vertex x + y * (width + 1), face x + y * width
	inline EditMesh Grid(int width, int height, double size = 16.0)
	{
		std::vector<Vector3d> points;
		std::vector<std::vector<Index>> faces;
		for (int y = 0; y <= height; ++y)
		{
			for (int x = 0; x <= width; ++x)
				points.push_back({x * size, y * size, 0.0});
		}
		const Index row = static_cast<Index>(width) + 1;
		for (Index y = 0; y < static_cast<Index>(height); ++y)
		{
			for (Index x = 0; x < static_cast<Index>(width); ++x)
				faces.push_back({x + y * row, x + (y + 1) * row, x + 1 + (y + 1) * row, x + 1 + y * row});
		}
		return Make(points, faces);
	}

	inline EditMesh Torus(int around, int across, double big = 96.0, double small = 32.0)
	{
		std::vector<Vector3d> points;
		std::vector<std::vector<Index>> faces;
		for (int i = 0; i < around; ++i)
		{
			for (int j = 0; j < across; ++j)
			{
				const double a = i * 2.0 * std::numbers::pi / around, b = j * 2.0 * std::numbers::pi / across;
				points.push_back({std::cos(a) * (big + small * std::cos(b)), std::sin(a) * (big + small * std::cos(b)), small * std::sin(b)});
				const auto at = [&](int x, int y) { return static_cast<Index>(x % around * across + y % across); };
				faces.push_back({at(i, j), at(i, j + 1), at(i + 1, j + 1), at(i + 1, j)});
			}
		}
		return Make(points, faces);
	}

	/// Two rings of corners and a tip at both ends, all with their own widths
	inline EditMesh Gem(Random& random, int sides)
	{
		std::vector<Vector3d> points{{0, 0, -64}, {0, 0, 64}};
		std::vector<std::vector<Index>> faces;
		for (int ring = 0; ring < 2; ++ring)
		{
			for (int i = 0; i < sides; ++i)
			{
				const double a = i * 2.0 * std::numbers::pi / sides, far = Between(random, 40.0, 60.0);
				points.push_back({std::cos(a) * far, std::sin(a) * far, ring ? 24.0 : -24.0});
			}
		}
		const auto at = [&](int ring, int i) { return static_cast<Index>(2 + ring * sides + i % sides); };
		for (int i = 0; i < sides; ++i)
		{
			faces.push_back({0, at(0, i), at(0, i + 1)});
			faces.push_back({at(0, i), at(1, i), at(1, i + 1), at(0, i + 1)});
			faces.push_back({1, at(1, i + 1), at(1, i)});
		}
		return Make(points, faces);
	}

	/// Uv or world mapping on every face, with some materials and groups
	inline void Dress(EditMesh& mesh, Random& random)
	{
		const bool world = Whole(random, 0, 1);
		for (const auto f : mesh.Faces())
		{
			mesh.SetMaterial(f, static_cast<Index>(Whole(random, 0, 1)));
			if (Whole(random, 0, 3) == 0)
				mesh.SetSmoothing(f, static_cast<Index>(Whole(random, 0, 7)));
			if (world)
				PutWorldTexture(mesh, f);
			else
			{
				for (const auto l : mesh.FaceLoops(f))
				{
					const auto at = mesh.Position(mesh.LoopVertex(l));
					mesh.SetUv(l, {static_cast<float>((at.x + at.z * 0.3) * 4.0), static_cast<float>((at.y - at.z) * 4.0)});
				}
			}
		}
	}

	/// Empty when each edge's faces go along it as often one way as the other: closed, whatever it looks like
	inline std::string Open(const EditMesh& mesh)
	{
		for (const auto e : mesh.Edges())
		{
			int sum = 0;
			for (const auto l : mesh.EdgeLoops(e))
				sum += mesh.LoopVertex(l) == mesh.EdgeVertex(e, 0) ? 1 : -1;
			if (sum)
				return "open at edge " + std::to_string(e);
			if (mesh.IsWire(e))
				return "loose edge " + std::to_string(e);
		}
		return {};
	}

	/// Moved about, cut up, and parts of it joined, but still closed when it was
	inline void Rough(EditMesh& mesh, Random& random, double by)
	{
		for (const auto v : mesh.Vertices())
			mesh.SetPosition(v, mesh.Position(v) + Vector3d(Between(random, -by, by), Between(random, -by, by), Between(random, -by, by)));
		if (Whole(random, 0, 2) == 0)
		{
			for (const auto f : mesh.Faces())
				mesh.SelectFace(f, Whole(random, 0, 2) == 0);
			Triangulate(mesh, QuadCut::Beauty, PolygonCut::Beauty);
			mesh.SelectNone();
		}
		if (Whole(random, 0, 2) == 0)
		{
			for (int i = 0; i < 4; ++i)
			{
				const auto e = static_cast<Index>(Whole(random, 0, static_cast<int>(mesh.EdgeEnd()) - 1));
				if (!mesh.HasEdge(e) || !mesh.IsContinuous(e))
					continue;
				auto joined = mesh;
				// two faces back to back become one
				if (joined.DissolveEdge(e) && Open(joined).empty())
					mesh = std::move(joined);
			}
		}
	}

	/// kind says which, so that a seed goes through all of them. With flat every face is
	inline EditMesh Solid(Random& random, int kind, bool flat = false)
	{
		EditMesh mesh;
		switch (kind % 6)
		{
		case 0:
			mesh = Cube();
			break;
		case 1:
			mesh = Torus(Whole(random, 3, 9), Whole(random, 3, 7));
			break;
		case 2:
			mesh = Gem(random, Whole(random, 3, 9));
			break;
		default:
			// boxes grown on boxes, with corners that go in
			mesh = Cube();
			for (int i = 0; i < Whole(random, 1, 3); ++i)
			{
				std::vector<Index> faces;
				for (const auto f : mesh.Faces())
					faces.push_back(f);
				SelectFaces(mesh, std::vector{faces[static_cast<std::size_t>(Whole(random, 0, static_cast<int>(faces.size()) - 1))]});
				Inset inset(std::move(mesh), {});
				inset.Set({Between(random, 6.0, 12.0), 0.0, true, false});
				const auto chosen = SelectedFaces(inset.Mesh());
				const auto normal = inset.Mesh().FaceNormal(chosen[0]);
				Extrusion extrusion(std::move(inset.Mesh()), Extrusion::Kind::Region);
				extrusion.Move(normal * Between(random, -20.0, 40.0), false);
				mesh = std::move(extrusion.Mesh());
			}
			mesh.SelectNone();
			break;
		}
		if (flat && kind % 6 > 2 && Whole(random, 0, 1))
			return mesh;
		if (kind % 6 != 0 || Whole(random, 0, 1))
			Rough(mesh, random, kind % 6 == 0 ? 8.0 : 1.5);
		if (flat)
		{
			for (const auto f : mesh.Faces())
				mesh.SelectFace(f, true);
			Triangulate(mesh, QuadCut::Beauty, PolygonCut::Beauty);
			mesh.SelectNone();
		}
		return mesh;
	}

	inline std::string Finite(const EditMesh& mesh)
	{
		for (const auto v : mesh.Vertices())
		{
			const auto at = mesh.Position(v);
			if (!std::isfinite(at.x + at.y + at.z) || std::abs(at.x) + std::abs(at.y) + std::abs(at.z) > 1.0e7)
				return "far vertex " + std::to_string(v);
		}
		for (const auto f : mesh.Faces())
		{
			for (const auto l : mesh.FaceLoops(f))
			{
				if (!std::isfinite(mesh.Uv(l).u + mesh.Uv(l).v))
					return "uv of face " + std::to_string(f);
			}
			for (int i = 0; i < 4; ++i)
			{
				if (!std::isfinite(mesh.Mapping(f).uAxis[i] + mesh.Mapping(f).vAxis[i]))
					return "mapping of face " + std::to_string(f);
			}
		}
		return {};
	}

	/// The first two faces where an edge of one goes through the other, away from their edges
	inline std::string Crossing(const EditMesh& mesh)
	{
		struct Part
		{
			Vector3d at[3];
			Vector3d low, high;
			Index face;
		};
		std::vector<Part> parts;
		std::vector<Index> loops;
		for (const auto f : mesh.Faces())
		{
			mesh.Triangulate(f, loops);
			for (std::size_t i = 0; i + 2 < loops.size(); i += 3)
			{
				Part part{{mesh.Position(mesh.LoopVertex(loops[i])), mesh.Position(mesh.LoopVertex(loops[i + 1])), mesh.Position(mesh.LoopVertex(loops[i + 2]))}, {}, {}, f};
				part.low = part.high = part.at[0];
				for (const auto& at : part.at)
				{
					for (std::size_t k = 0; k < 3; ++k)
					{
						part.low[k] = std::min(part.low[k], at[k]);
						part.high[k] = std::max(part.high[k], at[k]);
					}
				}
				parts.push_back(part);
			}
		}
		constexpr double Least = 1.0e-4;
		for (const auto& one : parts)
		{
			for (const auto& two : parts)
			{
				if (one.face == two.face || one.low.x > two.high.x || two.low.x > one.high.x || one.low.y > two.high.y || two.low.y > one.high.y || one.low.z > two.high.z || two.low.z > one.high.z)
					continue;
				auto normal = Cross(two.at[1] - two.at[0], two.at[2] - two.at[0]);
				if (Normalize(normal) < 1.0e-6)
					continue;
				for (int i = 0; i < 3; ++i)
				{
					const auto &a = one.at[i], &b = one.at[(i + 1) % 3];
					const double from = Dot(a - two.at[0], normal), to = Dot(b - two.at[0], normal);
					if (!((from > Least && to < -Least) || (from < -Least && to > Least)))
						continue;
					const auto at = a + (b - a) * (from / (from - to));
					bool inside = true;
					for (int k = 0; k < 3; ++k)
					{
						auto along = two.at[(k + 1) % 3] - two.at[k];
						Normalize(along);
						inside = inside && Dot(Cross(along, at - two.at[k]), normal) > Least * 10.0;
					}
					if (inside)
						return "faces " + std::to_string(one.face) + " and " + std::to_string(two.face) + " cross";
				}
			}
		}
		return {};
	}

	inline double Volume(const EditMesh& mesh)
	{
		double sum = 0.0;
		for (const auto f : mesh.Faces())
			sum += Dot(mesh.FaceCentre(f), mesh.FaceNormal(f)) * mesh.FaceArea(f) / 3.0;
		return sum;
	}

	inline void SelectSome(EditMesh& mesh, Random& random, int oneIn)
	{
		std::vector<Index> faces;
		for (const auto f : mesh.Faces())
		{
			if (Whole(random, 1, oneIn) == 1)
				faces.push_back(f);
		}
		SelectFaces(mesh, faces);
	}

	/// The texel at a corner
	inline Vector3d TexelAt(const EditMesh& mesh, Index l)
	{
		const auto& mapping = mesh.Mapping(mesh.LoopFace(l));
		const auto at = mesh.Position(mesh.LoopVertex(l));
		double u = mesh.Uv(l).u, v = mesh.Uv(l).v;
		if (mapping.mapping == hammermesh::BrushMapping)
			hammermesh::BrushTexel(mapping, &at.x, u, v);
		return {u, v, 0.0};
	}
}
