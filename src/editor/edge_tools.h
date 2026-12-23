#pragma once

#include "editor/edit_mesh.h"

#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <utility>
#include <vector>

// Edit Mode's tools for vertices and edges. They change what they're told to, not what's selected, and leave the texture
// where it was

namespace gmx::editor
{
	using Elements = EditMesh::Elements;
	/// Of an EditMesh
	using Indices = std::vector<std::uint32_t>;

	struct Subdivision
	{
		/// A quad with two edges at one corner cut
		enum class Corner
		{
			InnerVertex,
			Path,
			StraightCut,
			Fan,
		};

		int cuts = 1;
		/// 0 is flat, 1 as round as the faces' normals make it
		double smoothness = 0.0;
		/// Faces with one edge cut only get more corners
		bool ngons = true;
		Corner corner = Corner::StraightCut;
	};
	struct Subdivided
	{
		/// All the new ones
		Indices vertices;
		/// The parts of the edges that were cut
		Indices along;
		/// Through the faces
		Indices across;
		/// New ones, in place of those that were there
		Indices faces;
	};
	Subdivided Subdivide(EditMesh& mesh, std::span<const std::uint32_t> edges, const Subdivision& how);

	/// The edges a loop cut goes through, in order, as many faces between them when it's closed, else one fewer. It stops
	/// at anything but a quad
	struct EdgeRing
	{
		Indices edges;
		Indices faces;

		bool Closed() const { return !faces.empty() && edges.size() == faces.size(); }
	};
	EdgeRing RingOf(const EditMesh& mesh, std::uint32_t e);
	/// The lines cuts across a ring make, a pair of points each. Without any faces a point twice for each cut
	std::vector<std::pair<math::Vector3d, math::Vector3d>> LinesAcross(const EditMesh& mesh, const EdgeRing& ring, int cuts, double smoothness = 0.0);
	Subdivided CutRing(EditMesh& mesh, const EdgeRing& ring, int cuts, double smoothness = 0.0);

	/// Where vertices and uvs come to be
	struct Moves
	{
		std::vector<std::pair<std::uint32_t, math::Vector3d>> positions;
		/// By loop
		std::vector<std::pair<std::uint32_t, hammermesh::Float2>> uvs;

		/// With uvs that keep the texture where it is on the faces around them
		static Moves To(const EditMesh& mesh, std::vector<std::pair<std::uint32_t, math::Vector3d>> positions);
		void Apply(EditMesh& mesh) const;
		/// Whose vertices and corners have the same numbers
		void Apply(hammermesh::MeshData& mesh) const;
	};

	struct SlideHow
	{
		/// -1 to 1
		double factor = 0.0;
		/// As far from one side as the active one is
		bool even = false;
		/// From the other side
		bool flipped = false;
		bool clamp = true;
		/// Which way 1 goes when it isn't clamped
		int side = 0;
	};

	/// Edges sliding along the ones beside them, as Blender's Edge Slide
	class EdgeSlide
	{
	public:
		struct Vertex
		{
			std::uint32_t vertex = EditMesh::None;
			math::Vector3d from;
			/// How far it goes for 1 and for -1. 0 0 0 where there's nothing to slide along
			math::Vector3d sides[2];
			/// Which run of edges it's in
			std::uint32_t run = 0;
		};

		/// Empty when a vertex has more than two of the edges, or one of them doesn't have one or two faces
		static EdgeSlide Of(const EditMesh& mesh, std::span<const std::uint32_t> edges);
		/// Vertices with two edges sliding from one end to the other
		static EdgeSlide Along(const EditMesh& mesh, std::span<const std::uint32_t> vertices);

		bool Empty() const { return vertices.empty(); }
		/// A run's sides changed round
		void Turn(std::uint32_t run);
		std::vector<std::pair<std::uint32_t, math::Vector3d>> At(const SlideHow& how, std::size_t active) const;

		std::vector<Vertex> vertices;
		std::uint32_t runs = 0;
	};

	/// Vertices sliding along one of their edges each, as Blender's Vertex Slide
	class VertexSlide
	{
	public:
		struct Vertex
		{
			std::uint32_t vertex = EditMesh::None;
			math::Vector3d from;
			std::vector<math::Vector3d> to;
			std::size_t picked = 0;
		};

		/// Without those that have no edges
		static VertexSlide Of(const EditMesh& mesh, std::span<const std::uint32_t> vertices);

		bool Empty() const { return vertices.empty(); }
		/// Each takes the edge that goes most that way
		void Pick(const math::Vector3d& way);
		std::vector<std::pair<std::uint32_t, math::Vector3d>> At(const SlideHow& how, std::size_t active) const;

		std::vector<Vertex> vertices;
	};

	/// Edges between vertices that share a face. Returns them
	Indices ConnectInFaces(EditMesh& mesh, std::span<const std::uint32_t> vertices);
	/// The shortest straight way from one to another over the faces between them, cut. Empty when there's none
	Indices ConnectPath(EditMesh& mesh, std::uint32_t from, std::uint32_t to);

	void DissolveVertices(EditMesh& mesh, std::span<const std::uint32_t> vertices);
	/// vertices: those left with two edges go too
	void DissolveEdges(EditMesh& mesh, std::span<const std::uint32_t> edges, bool vertices);
	struct DissolveHow
	{
		/// Faces whose fronts differ by less, in radians
		double angle = 0.0;
		/// Vertices on open edges between faces as well
		bool boundaries = false;
		// What keeps faces apart
		bool materials = true;
		bool uvs = true;
	};
	void DissolveLimited(EditMesh& mesh, std::span<const std::uint32_t> faces, const DissolveHow& how);

	/// Vertices put together at a place. Returns the one that's left, keep when that isn't None
	std::uint32_t Merge(EditMesh& mesh, std::span<const std::uint32_t> vertices, const math::Vector3d& at, std::uint32_t keep = EditMesh::None);
	/// Each part the edges join put together at its middle. Returns what's left of them
	Indices Collapse(EditMesh& mesh, std::span<const std::uint32_t> edges);

	/// How far something is from where the mouse pulls
	using Pull = std::function<double(const math::Vector3d& at)>;
	/// The mesh opened along edges, or at vertices when there are none. Returns the side that's pulled away, nothing when it
	/// couldn't
	Elements Rip(EditMesh& mesh, std::span<const std::uint32_t> edges, std::span<const std::uint32_t> vertices, const Pull& from);

	/// An edge between two faces put between the next two of their corners. None when it can't be, with nothing changed
	std::uint32_t RotateEdge(EditMesh& mesh, std::uint32_t e, bool counterclockwise);

	/// A mesh of some of another's faces, with loose edges and vertices, and only the materials it needs
	hammermesh::MeshData Extract(const hammermesh::MeshData& mesh, const Elements& what);
}
