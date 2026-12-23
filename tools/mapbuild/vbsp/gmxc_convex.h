#pragma once

// Meshes as brushes and what collides with them, for gmxc_map.cpp. C++23

#include "gmxc_map.h"

#include "gmx/math/matrix.h"

#include <optional>
#include <span>
#include <vector>

namespace gmxc
{
	/// A mesh's faces, in order
	using FaceList = std::vector<std::uint32_t>;

	/// The parts of a mesh that don't touch each other, by their first face
	std::vector<FaceList> PartsOf(const hammermesh::MeshData& mesh);

	/// A part with no dents or gaps as a brush, each side's faces first seen from the front. Nothing for any other. drawn is
	/// off when a side can't be drawn as all of its faces are. matrix takes the mesh to the world
	std::optional<MapBrush> BrushOf(const hammermesh::MeshData& mesh, std::span<const std::uint32_t> faces, const gmx::math::Matrix3x4d& matrix, FaceList& sideFaces);

	/// Some of a mesh's faces, with the vertices they have
	hammermesh::MeshData FacesOf(const hammermesh::MeshData& mesh, std::span<const std::uint32_t> faces);

	/// The smallest convex shape around a mesh's points, in triangles. Empty for one that's flat
	hammermesh::MeshData HullOf(const hammermesh::MeshData& mesh);
}
