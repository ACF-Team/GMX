#pragma once

#include "editor/edit_mesh.h"
#include "editor/mesh_parts.h"
#include "editor/object.h"

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace gmx::editor
{
	enum class SelectHow
	{
		Set,
		Add,
		Remove,
	};

	/// As Blender's Select Similar
	enum class SimilarBy
	{
		VertexNormal,
		VertexFaces,
		VertexEdges,
		EdgeLength,
		EdgeDirection,
		EdgeFaces,
		EdgeAngle,
		Material,
		Area,
		Sides,
		Perimeter,
		FaceNormal,
		Coplanar,
	};
	enum class Compare
	{
		Equal,
		Greater,
		Less,
		Different,
	};

	/// What stops Select Linked
	struct Delimit
	{
		/// Faces that don't agree which side is the front
		bool normal = false;
		bool material = false;
		bool uv = false;

		bool Any() const { return normal || material || uv; }
	};

	struct PathChoice
	{
		/// Across faces too, for edges only across them
		bool faceStep = false;
		/// By how many there are, not how long it is
		bool topology = false;
		/// All of the shortest ones
		bool fill = false;
	};

	struct NonManifoldChoice
	{
		bool wire = true;
		bool boundaries = true;
		bool multipleFaces = true;
		bool nonContiguous = true;
		bool vertices = true;
	};

	/// Changes what's selected of a mesh, by how it's joined together. What's hidden is left alone
	class PartsSelector
	{
	public:
		static constexpr std::uint32_t None = MeshParts::None;

		/// links is made from the mesh, and the other kinds of parts follow already
		PartsSelector(const MeshParts& parts, const hammermesh::MeshData& mesh, const EditMesh& links) : parts_(parts), mesh_(mesh), links_(links) {}

		/// With the other kinds worked out
		MeshParts Finish();

		void Clear();
		/// One of a kind, by what's picked: an edge is its vertices when those are
		void Put(PartKind kind, std::uint32_t index, bool on);
		void Put(PartKind kind, std::span<const std::uint32_t> all, bool on);
		void SetActive(PartKind kind, std::uint32_t index) { parts_.SetActive(kind, index); }

		/// The loop through an edge, of faces when only those are picked, or its ring. toggle keeps the others, and takes it out
		/// when the edge is selected. A boundary goes to its corners first, again for all of it
		void Loop(std::uint32_t edge, bool ring, bool toggle);
		/// Those of every selected edge
		void Loops(bool ring);
		/// Edges round the selected faces
		void BoundaryLoop();

		void Linked(const Delimit& delimit);
		void LinkedFrom(PartKind kind, std::uint32_t index, bool on, const Delimit& delimit);
		/// Faces beside the selected ones that turn no more than some degrees
		void LinkedFlat(double degrees);

		void More(bool faceStep);
		void Less(bool faceStep);

		/// Between two of a kind. Takes it out when all of it is selected. False when there's none
		bool Path(PartKind kind, std::uint32_t from, std::uint32_t to, const PathChoice& choice);

		void Similar(SimilarBy by, Compare compare, double threshold);
		void NonManifold(const NonManifoldChoice& choice);
		void Loose();
		/// Faces whose every edge has more than two
		void Interior();
		void BySides(std::uint32_t sides, Compare compare);
		/// Edges that bend by more than some degrees
		void Sharp(double degrees);
		void Random(double ratio, std::uint32_t seed, bool on);
		void Mirror(const std::array<bool, 3>& axes, bool extend);

	private:
		std::uint32_t CountOf(PartKind kind) const { return static_cast<std::uint32_t>(parts_.All(kind).size()); }
		bool Hidden(PartKind kind, std::uint32_t index) const;
		bool EdgeShown(std::uint32_t edge) const;
		std::vector<std::uint32_t> PathOf(PartKind kind, std::uint32_t from, std::uint32_t to, const PathChoice& choice) const;
		std::vector<std::uint32_t> Between(PartKind kind, std::uint32_t from, std::uint32_t to) const;
		void Spread(PartKind kind, std::vector<std::uint32_t> from, bool on, const Delimit& delimit);
		bool Stops(std::uint32_t edge, const Delimit& delimit) const;

		void FollowTouched();

		MeshParts parts_;
		/// Of the kind that's picked, those that were put
		std::vector<std::uint32_t> touched_;
		const hammermesh::MeshData& mesh_;
		const EditMesh& links_;
	};

	/// The mesh with what's selected hidden, or with unselected all else. Null when that changes nothing
	std::shared_ptr<hammermesh::MeshData> HideParts(const hammermesh::MeshData& mesh, const EditMesh& links, const MeshParts& parts, bool unselected);
	/// With everything shown. select adds what was hidden to parts. Null when nothing's hidden
	std::shared_ptr<hammermesh::MeshData> RevealParts(const hammermesh::MeshData& mesh, MeshParts& parts, bool select);
}
