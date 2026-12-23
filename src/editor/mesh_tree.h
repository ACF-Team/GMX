#pragma once

#include "editor/array_pages.h"
#include "editor/box_tree.h"
#include "editor/region.h"

#include "hammer/hammermesh.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace gmx::editor
{
	struct Showing
	{
		/// The mesh, to leave out what's hidden in it. Null for everything
		const hammermesh::MeshData* hidden = nullptr;
		/// Whether faces seen from behind are there
		bool backs = true;
	};

	struct MeshHit
	{
		/// In lengths of the ray
		double along = 0.0;
		math::Vector3d point;
		/// Out of the face's front
		math::Vector3d normal;
		std::uint32_t face = 0;
		/// The face's nearest corner to the point, and that corner's vertex
		std::uint32_t corner = 0;
		std::uint32_t vertex = 0;
		/// The corner the face's nearest edge starts at, and the edge. None in a mesh whose edges aren't made
		std::uint32_t side = 0;
		std::uint32_t edge = 0;
		/// Hit from behind
		bool back = false;
	};

	/// Where things are looked at from, to leave out what's behind faces
	struct Eye
	{
		/// Or for a view without perspective the way it looks
		math::Vector3d point;
		bool parallel = false;
		/// A view without perspective may show only what's in front of a plane
		std::optional<Plane> cut = std::nullopt;
	};

	struct MeshChoice
	{
		/// Only what's all inside
		bool whole = false;
		/// Nullopt for what's behind faces as well. A face or an edge counts as seen when one of a few places on it is
		std::optional<Eye> eye;
		Showing showing;
		Threads threads = Threads::All;
		/// With an eye, whether something that isn't in the mesh covers a place. Called from several threads at once
		std::function<bool(const math::Vector3d& point)> covered = nullptr;
	};

	/// A tree over a mesh's faces, with the edges and vertices no face has. Holds on to the arrays it was made from, never
	/// changes, and shares what's the same with the tree it was made from
	class MeshTree
	{
	public:
		static constexpr std::uint32_t None = BoxTree::None;

		explicit MeshTree(const hammermesh::MeshData& mesh, Threads threads = Threads::All);

		/// Whether it's this mesh's, vertices and faces
		bool Fits(const hammermesh::MeshData& mesh) const;
		/// For the mesh with vertices moved: only what's around them is worked out again. Null when its faces aren't the same
		std::shared_ptr<const MeshTree> Moved(const hammermesh::MeshData& mesh, Threads threads = Threads::All) const;
		/// The same when it's known already which pieces' faces moved. Some more than those is fine
		std::shared_ptr<const MeshTree> Moved(const hammermesh::MeshData& mesh, std::span<const std::uint32_t> pieces, Threads threads = Threads::All) const;
		/// Moved so much that one made again finds things faster
		bool Worn() const { return boxes_.Worn(); }

		const Box& Bounds() const { return boxes_.Bounds(); }
		const BoxTree& Boxes() const { return boxes_; }
		/// The vertices of what's in one of its pieces, some more than once
		std::vector<std::uint32_t> VerticesIn(std::size_t piece) const;
		/// Whether both have the very same piece of the tree
		bool Shares(const MeshTree& other, std::size_t piece) const;

		/// The nearest face, the lowest of those in the same place. The corner and edge nearest once scale is applied
		std::optional<MeshHit> Cast(const Ray& ray, const Showing& showing = {}, const math::Vector3d& scale = {1, 1, 1}) const;

		// In order, each once
		std::vector<std::uint32_t> Faces(const Region& region, const MeshChoice& choice = {}) const;
		std::vector<std::uint32_t> Edges(const Region& region, const MeshChoice& choice = {}) const;
		std::vector<std::uint32_t> Vertices(const Region& region, const MeshChoice& choice = {}) const;
		/// In when all of it is, without faces its edges and vertices
		Side Against(const Region& region) const;

		/// Any part within a distance of a point, measured after scale
		std::vector<std::uint32_t> FacesNear(const math::Vector3d& point, double radius, const Showing& showing = {},
			const math::Vector3d& scale = {1, 1, 1}) const;
		std::vector<std::uint32_t> VerticesNear(const math::Vector3d& point, double radius, const Showing& showing = {},
			const math::Vector3d& scale = {1, 1, 1}) const;

		/// Whether a face is between a point and the eye. Those with the vertex, or with both, don't count
		bool Covered(const math::Vector3d& point, const Eye& eye, const Showing& showing, std::uint32_t vertex = None, std::uint32_t other = None) const;

	private:
		// What stays when vertices move. A tree's items are the faces, then the loose edges, then the loose vertices
		struct Layout
		{
			hammermesh::Array<std::uint32_t> firstArray, sizeArray, cornerArray, cornerEdges;
			ArrayPages<std::uint32_t> first, size, cornerVerts;
			hammermesh::Array<hammermesh::EdgeVerts> edges;
			std::vector<std::uint32_t> looseEdges, looseVertices;
			std::uint32_t count = 0;

			bool Same(const hammermesh::MeshData& mesh) const;
		};

		// Of a face, or a loose edge or vertex with None for the rest
		struct Triangle
		{
			std::uint32_t item;
			std::uint32_t vertices[3];
		};
		// A piece's triangles in the order of its items
		struct Triangles
		{
			// Where each item's start, and the end. Empty when they have one each
			std::vector<std::uint32_t> first;
			std::vector<Triangle> all;

			std::pair<std::uint32_t, std::uint32_t> Of(std::uint32_t place) const
			{
				return first.empty() ? std::pair{place, place + 1} : std::pair{first[place], first[place + 1]};
			}
		};

		MeshTree() = default;

		math::Vector3d At(std::uint32_t vertex) const;
		Box BoxOf(std::uint32_t item) const;
		std::shared_ptr<const Triangles> TrianglesOf(const BoxTree::Piece& piece) const;
		std::vector<std::uint32_t> MovedFrom(const MeshTree& before, Threads threads) const;
		void Refit(const MeshTree& before, std::span<const std::uint32_t> touched, Threads threads);
		math::Vector3d NormalOf(std::uint32_t face) const;
		bool FaceShown(std::uint32_t face, const Showing& showing) const;
		bool VertexShown(std::uint32_t vertex, const Showing& showing) const;
		bool Seen(const std::vector<math::Vector3d>& part, const MeshChoice& choice, std::uint32_t vertex, std::uint32_t other) const;
		template <class Fn>
		std::vector<std::uint32_t> OnlySeen(std::vector<std::uint32_t> all, const MeshChoice& choice, Fn&& seen) const;
		template <class Fn>
		std::vector<std::uint32_t> Gather(const Region& region, const MeshChoice& choice, std::size_t total, Fn&& add) const;

		std::shared_ptr<const Layout> layout_;
		hammermesh::Array<hammermesh::Double3> positions_;
		ArrayPages<hammermesh::Double3> pages_;
		BoxTree boxes_;
		std::vector<std::shared_ptr<const Triangles>> triangles_;
	};
	using MeshTreePtr = std::shared_ptr<const MeshTree>;

	/// The mesh's tree, kept in it: the one it has when that fits, else that one with what moved, else a new one.
	/// A changed copy of a mesh still has the old one's, so nothing has to be handed over. Several threads can ask at once,
	/// but not while the mesh is copied or changed
	MeshTreePtr TreeOf(const hammermesh::MeshData& mesh, Threads threads = Threads::All);
	/// Null when it has none that fits
	MeshTreePtr MadeTreeOf(const hammermesh::MeshData& mesh);
}
