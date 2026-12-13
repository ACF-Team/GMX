#include "gmxc_triangles.h"

#include "gmx/world/mesh_simplify.h"

#include <algorithm>

namespace gmxc
{
	double SimplifyMesh(const std::vector<MeshVertex>& vertices, const std::vector<MeshTriangle>& triangles, double error, double grid,
		std::vector<MeshTriangle>& kept)
	{
		gmx::world::TriangleMesh mesh;
		std::uint32_t materials = 0;
		for (const auto& vertex : vertices)
		{
			gmx::world::MeshVertex out;
			out.position = gmx::math::Vector3d(vertex.position[0], vertex.position[1], vertex.position[2]);
			out.texture[0] = vertex.texel[0];
			out.texture[1] = vertex.texel[1];
			mesh.vertices.push_back(out);
		}
		for (const auto& triangle : triangles)
		{
			mesh.triangles.push_back({{triangle.vertices[0], triangle.vertices[1], triangle.vertices[2]}, triangle.material});
			materials = std::max(materials, triangle.material + 1);
		}
		mesh.materials.resize(materials);
		auto simplified = gmx::world::Simplify(mesh, error, grid);
		kept.clear();
		for (const auto& triangle : simplified.mesh.triangles)
		{
			MeshTriangle out{};
			for (int k = 0; k < 3; ++k)
				out.vertices[k] = simplified.sources[triangle.vertices[k]];
			out.material = triangle.material;
			kept.push_back(out);
		}
		return simplified.error;
	}
}
