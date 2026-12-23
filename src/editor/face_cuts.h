#pragma once

#include "editor/edit_mesh.h"

#include <cstdint>
#include <span>
#include <vector>

namespace gmx::editor
{
	/// A face on its own plane, for what's inside it. Its outline goes round to the left
	struct FlatFace
	{
		struct Point
		{
			double x = 0.0;
			double y = 0.0;
		};

		FlatFace(const EditMesh& mesh, std::uint32_t f);

		Point On(const math::Vector3d& point) const { return {math::Dot(point - origin, right), math::Dot(point - origin, up)}; }
		/// A point right on the outline can be either
		bool Inside(const Point& point) const;
		bool Inside(const math::Vector3d& point) const { return Inside(On(point)); }
		/// Whether a line between two places on the outline stays inside
		bool Through(const Point& a, const Point& b) const;

		math::Vector3d origin, right, up;
		std::vector<std::uint32_t> vertices;
		std::vector<Point> outline;
		/// How far it reaches from its first vertex
		double size = 0.0;
	};

	struct MeshPlace
	{
		enum class On
		{
			Vertex,
			Edge,
			Face,
			/// Beside the mesh
			Nothing,
		};
		On on = On::Nothing;
		std::uint32_t index = EditMesh::None;
		/// Along an edge from its first vertex, 0 to 1
		double t = 0.0;
		math::Vector3d at;

		static MeshPlace Vertex(const EditMesh& mesh, std::uint32_t v) { return {On::Vertex, v, 0.0, mesh.Position(v)}; }
		static MeshPlace Edge(const EditMesh& mesh, std::uint32_t e, double t)
		{
			return {On::Edge, e, t, math::Lerp(mesh.Position(mesh.EdgeVertex(e, 0)), mesh.Position(mesh.EdgeVertex(e, 1)), t)};
		}
	};

	/// Straight across one face
	struct FaceCut
	{
		std::uint32_t face = EditMesh::None;
		MeshPlace from, to;
	};

	/// A place a cut goes through, and how far along the cut it is
	struct CutPlace
	{
		double along = 0.0;
		MeshPlace place;
	};
	/// The parts of a straight cut that are in a face, from where it meets the face
	void AddFaceCuts(const EditMesh& mesh, std::uint32_t f, std::vector<CutPlace> places, std::vector<FaceCut>& cuts);

	/// All of them at once. Where they cross or touch they're joined, those that end inside a face are left out. Uvs and
	/// everything else stay where they were. Returns the edges along them
	std::vector<std::uint32_t> CutFaces(EditMesh& mesh, std::span<const FaceCut> cuts);
}
