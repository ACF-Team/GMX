#pragma once

// Triangle meshes gmxbsp stores as tiles' meshes, and their simplification for far LOD (gmx/world/mesh_simplify.h).
// This header is C++17, as gmxbsp is built. The simplifier is C++23, built on its own (gmxc_triangles.cpp)

#include <cstdint>
#include <string>
#include <vector>

namespace gmxc
{
	struct MeshVertex
	{
		double position[3];
		/// In texels
		double texel[2];
		/// 0xAARRGGBB
		std::uint32_t colour = 0xFFFFFFFFu;
		/// 0xAARRGGBB: a four-way blend material's weights, as gmxmap::Vertex::blend
		std::uint32_t blend = 0;
	};

	/// Clockwise seen from its front, as Source's faces
	struct MeshTriangle
	{
		std::uint32_t vertices[3];
		/// In the mesh's materials
		std::uint32_t material;
	};

	struct TriangleMesh
	{
		std::vector<MeshVertex> vertices;
		std::vector<MeshTriangle> triangles;
		std::vector<std::string> materials;
	};

	/// The triangles left of a mesh simplified to within error of its surface, in world units, on its own vertices (they keep
	/// their material), and the error reached. Vertices on a line x or y = a multiple of grid stay, so meshes cut on that grid
	/// still meet
	double SimplifyMesh( const std::vector<MeshVertex> &vertices, const std::vector<MeshTriangle> &triangles, double error, double grid,
		std::vector<MeshTriangle> &kept );
}
