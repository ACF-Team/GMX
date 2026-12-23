#pragma once

#include "editor/edit_mesh.h"

#include <cstdint>
#include <span>
#include <vector>

namespace gmx::editor
{
	/// Into a loop's face from its edge, a unit long and flat on the face. 0 0 0 for an edge or face without a size
	math::Vector3d Inward(const EditMesh& mesh, std::uint32_t loop);

	/// Where to go for each plane to move as far as given along its normal, or as near to it as they allow. The shortest way
	math::Vector3d EvenOffset(std::span<const math::Vector3d> normals, std::span<const double> distances);
	/// By 1 each
	math::Vector3d EvenOffset(std::span<const math::Vector3d> normals);
	/// What moves a vertex's faces by 1. Only the faces with a 1 in chosen, all of them when it's empty
	math::Vector3d VertexOffset(const EditMesh& mesh, std::uint32_t v, std::span<const std::uint8_t> chosen, bool even);

	/// A face's corner: along its edges to the corners before and after, and the face's normal
	struct Sector
	{
		math::Vector3d before;
		math::Vector3d after;
		math::Vector3d normal;
	};
	Sector SectorOf(const EditMesh& mesh, std::uint32_t loop);
	/// A way from a vertex put down onto the faces round it
	math::Vector3d OntoSectors(std::span<const Sector> sectors, const math::Vector3d& way);

	/// How a face's texture goes on from one of its edges
	struct EdgeTexture
	{
		math::Vector3d from;
		math::Vector3d to;
		/// Where it goes on to, flat on the face
		math::Vector3d away;
		math::Vector3d normal;
		/// At both ends, and what changes along away, in texels
		double ends[2][2] = {};
		double change[2] = {};
		hammermesh::FaceMapping mapping{};
		std::uint32_t material = 0;
		std::int32_t lightmapScale = 0;
		std::uint32_t smoothing = 0;

		/// Gives a face on that edge the texture and material, as if folded there
		void Put(EditMesh& mesh, std::uint32_t f) const;
	};

	/// How a face's texture lies on a plane
	struct PlaneTexture
	{
		math::Vector3d from;
		math::Vector3d change[2];
		double start[2] = {};
		hammermesh::FaceMapping mapping{};
		std::uint32_t material = 0;
		std::int32_t lightmapScale = 0;

		void Put(EditMesh& mesh, std::uint32_t f) const;
	};

	/// A face as it was, for what's made from it
	struct FaceCopy
	{
		std::vector<std::uint32_t> vertices;
		std::vector<math::Vector3d> points;
		std::vector<hammermesh::Float2> uvs;
		math::Vector3d normal;
		double area = 0.0;
		hammermesh::FaceMapping mapping{};
		std::uint32_t material = 0;
		std::int32_t lightmapScale = 0;
		std::uint32_t smoothing = 0;

		static FaceCopy Of(const EditMesh& mesh, std::uint32_t f);
		/// How much each corner counts there, as EditMesh::Weights
		void Weights(const math::Vector3d& point, std::vector<double>& weights) const;
		hammermesh::Float2 Uv(const math::Vector3d& point) const;
		/// From a to b as its corners go round. For a face past that edge, or with inside for one in this one's place
		EdgeTexture Along(const math::Vector3d& a, const math::Vector3d& b, bool inside = false) const;
		/// Turned about a point onto a plane
		PlaneTexture Turned(const math::Vector3d& about, const math::Vector3d& onto) const;

	private:
		/// What both of the texture's directions change by along x, y and z
		void Changes(math::Vector3d (&change)[2]) const;
	};

	/// The world's axes, for a face with nothing to go on from
	void PutWorldTexture(EditMesh& mesh, std::uint32_t f);
}
