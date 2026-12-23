#pragma once

#include "editor/runs.h"
#include "gmx/math/matrix.h"
#include "gmx/math/vector.h"

#include "hammer/hammermesh.h"

#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace gmx::editor
{
	/// Which corners each vertex and edge of a mesh has. Never changes, for every mesh with the same faces
	class MeshLinks
	{
	public:
		static constexpr std::uint32_t None = ~0u;

		explicit MeshLinks(const hammermesh::MeshData& mesh, Threads threads = Threads::All);
		bool Fits(const hammermesh::MeshData& mesh) const;

		/// A vertex's corners, in order
		std::span<const std::uint32_t> CornersOf(std::uint32_t vertex) const { return {corners_.data() + first_[vertex], first_[vertex + 1] - first_[vertex]}; }
		std::uint32_t FaceOf(std::uint32_t corner) const { return faces_[corner]; }
		/// The first corner an edge starts at, None for one no face has
		std::uint32_t CornerOfEdge(std::uint32_t edge) const { return edges_[edge]; }

	private:
		hammermesh::Array<std::uint32_t> faceFirst_, faceSize_, cornerVerts_, cornerEdges_;
		std::vector<std::uint32_t> first_, corners_, faces_, edges_;
	};
	using MeshLinksPtr = std::shared_ptr<const MeshLinks>;
	/// The one made before when it fits
	MeshLinksPtr LinksOf(const hammermesh::MeshData& mesh, const MeshLinksPtr& before = nullptr);

	struct SurfaceVertex
	{
		math::Vector3f place;
		math::Vector3f normal;
		float texel[2] = {};
		/// 0xAARRGGBB
		std::uint32_t color = 0xffffffff;
		/// A four-way blend material's weights
		std::uint32_t blend = 0;
	};
	/// The triangles of a mesh with one material, as the compiler makes them
	struct SurfacePart
	{
		/// In the mesh's
		std::uint32_t material = 0;
		std::vector<SurfaceVertex> vertices;
		std::vector<std::uint32_t> indices;
	};

	/// Out of a face's front, as long as twice its area
	math::Vector3d FaceNormal(const hammermesh::MeshData& mesh, std::uint32_t face);
	/// Faces that aren't hidden, by material. Places are from corner once matrix has moved them. Smooth where the faces
	/// at a vertex share a smoothing group, or without any where they're within 25 degrees. normals are the faces', when
	/// they're known already
	std::vector<SurfacePart> SurfaceOf(const hammermesh::MeshData& mesh, const MeshLinks& links, std::span<const std::uint32_t> faces, const math::Vector3d& corner,
		const math::Matrix3x4d* matrix = nullptr, std::span<const math::Vector3f> normals = {});

	/// Faces that look different in two meshes with the same faces, those next to a moved one with them. In order
	std::vector<std::uint32_t> ChangedFaces(const hammermesh::MeshData& before, const hammermesh::MeshData& after, const MeshLinks& links);
}
