#include "editor/edit_mesh.h"
#include "editor/subdivide.h"

#include <gtest/gtest.h>

#include <cmath>
#include <map>
#include <set>

using namespace gmx::editor;
using gmx::math::Vector3d;
using hammermesh::MeshData;

namespace
{
	void AddFace(MeshData& mesh, std::initializer_list<std::uint32_t> corners, std::uint32_t material)
	{
		mesh.faceFirst.push_back(mesh.CornerCount());
		mesh.faceSize.push_back(static_cast<std::uint32_t>(corners.size()));
		for (const auto v : corners)
			mesh.cornerVerts.push_back(v);
		mesh.SetMaterial(mesh.FaceCount() - 1, material);
	}

	/// A square, a triangle, an L of six corners and a dart, all flat and joined, with a loose edge
	MeshData Flat(const Vector3d& from = {})
	{
		MeshData mesh;
		for (const auto& [x, y] : {std::pair{0, 0}, {0, 64}, {64, 64}, {64, 0}, {32, 128}, {128, 0}, {128, -64}, {64, -64}, {96, -128}, {0, -64}, {0, -128}, {80, -80}, {500, 0}, {600, 0}})
			mesh.positions.push_back({from.x + x, from.y + y, from.z});
		mesh.materials = {"a", "b", "c"};
		AddFace(mesh, {0, 1, 2, 3}, 0);
		AddFace(mesh, {1, 4, 2}, 1);
		// around a corner that goes in
		AddFace(mesh, {0, 3, 7, 11, 10, 9}, 2);
		AddFace(mesh, {3, 5, 6, 7}, 1);
		AddFace(mesh, {7, 6, 8, 11}, 0);
		hammermesh::RebuildEdges(mesh);
		mesh.edges.push_back({12, 13});
		for (std::uint32_t f = 0; f < mesh.FaceCount(); ++f)
		{
			hammermesh::FaceMapping mapping = mesh.defaultMapping;
			mapping.mapping = f % 2 ? hammermesh::BrushMapping : hammermesh::UvMapping;
			mapping.scale[0] = 0.25f * static_cast<float>(f + 1);
			mesh.SetMapping(f, mapping);
			mesh.SetSmoothing(f, f);
			for (auto c = mesh.FaceStart(f); c < mesh.FaceStart(f) + mesh.FaceSize(f); ++c)
			{
				const auto& at = mesh.positions[mesh.cornerVerts[c]];
				mesh.SetUv(c, {static_cast<float>((at.x - from.x) * 2.0 + (at.y - from.y)), static_cast<float>((at.y - from.y) * -4.0 + f)});
			}
		}
		for (std::uint32_t v = 0; v < mesh.VertexCount(); ++v)
			mesh.SetColour(v, {{static_cast<std::uint8_t>(v * 10), 0, 0, 255}});
		return mesh;
	}

	double AreaOf(const MeshData& mesh, std::uint32_t material)
	{
		double area = 0.0;
		std::vector<std::uint32_t> corners;
		for (std::uint32_t f = 0; f < mesh.FaceCount(); ++f)
		{
			if (mesh.Material(f) != material)
				continue;
			hammermesh::Triangulate(mesh, f, corners);
			for (std::size_t i = 0; i + 2 < corners.size(); i += 3)
			{
				const auto at = [&](std::size_t k) { const auto& p = mesh.positions[mesh.cornerVerts[corners[i + k]]]; return Vector3d{p.x, p.y, p.z}; };
				area += Length(Cross(at(1) - at(0), at(2) - at(0))) * 0.5;
			}
		}
		return area;
	}
}

TEST(Subdivide, KeepsHowItLooks)
{
	for (const auto& from : {Vector3d{}, Vector3d{1000000, 1000000, 0}})
	{
		const auto mesh = Flat(from);
		for (const int cuts : {1, 2, 5})
		{
			const auto cut = SubdivideAll(mesh, cuts);
			// the L is four triangles, the dart two
			EXPECT_EQ(cut->FaceCount(), 9u * (cuts + 1) * (cuts + 1));
			auto edited = EditMesh::From(*cut);
			EXPECT_EQ(edited.Check(), "");
			EXPECT_EQ(edited.LeftOut(), 0u);
			EXPECT_EQ(cut->materials, mesh.materials);
			for (std::uint32_t m = 0; m < 3; ++m)
				EXPECT_NEAR(AreaOf(*cut, m), AreaOf(mesh, m), 1e-4);
			// no edge with more or fewer faces than there was
			std::map<std::uint32_t, int> open;
			for (const auto e : edited.Edges())
				++open[edited.EdgeFaceCount(e)];
			auto before = EditMesh::From(mesh);
			std::map<std::uint32_t, int> was;
			for (const auto e : before.Edges())
				++was[before.EdgeFaceCount(e)];
			EXPECT_EQ(open[0], was[0]);
			EXPECT_EQ(open[1], was[1] * (cuts + 1));
			for (std::uint32_t f = 0; f < cut->FaceCount(); ++f)
			{
				const auto old = cut->Smoothing(f);
				EXPECT_TRUE(cut->Mapping(f) == mesh.Mapping(old));
				for (auto c = cut->FaceStart(f); c < cut->FaceStart(f) + cut->FaceSize(f); ++c)
				{
					const auto& at = cut->positions[cut->cornerVerts[c]];
					EXPECT_NEAR(cut->Uv(c).u, (at.x - from.x) * 2.0 + (at.y - from.y), 1e-3);
					EXPECT_NEAR(cut->Uv(c).v, (at.y - from.y) * -4.0 + old, 1e-3);
				}
			}
			// the old ones are where they were
			for (std::uint32_t v = 0; v < mesh.VertexCount(); ++v)
				EXPECT_EQ(cut->Colour(v).v[0], mesh.Colour(v).v[0]);
		}
	}
}

TEST(Subdivide, NoTwoVerticesInAPlace)
{
	const auto cut = SubdivideAll(Flat(), 3);
	std::set<std::pair<long long, long long>> places;
	for (std::uint32_t v = 0; v < cut->VertexCount(); ++v)
		EXPECT_TRUE(places.emplace(std::llround(cut->positions[v].x * 1000.0), std::llround(cut->positions[v].y * 1000.0)).second);
}

TEST(Subdivide, HiddenStaysHidden)
{
	auto mesh = Flat();
	mesh.SetFaceHidden(0, true);
	mesh.SetVertexHidden(0, true);
	const auto cut = SubdivideAll(mesh, 1);
	std::uint32_t hidden = 0;
	for (std::uint32_t f = 0; f < cut->FaceCount(); ++f)
		hidden += cut->FaceHidden(f);
	EXPECT_EQ(hidden, 4u);
	EXPECT_TRUE(cut->VertexHidden(0));
	EXPECT_FALSE(cut->VertexHidden(8));
}
