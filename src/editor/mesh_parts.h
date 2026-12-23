#pragma once

#include "hammer/hammermesh.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace gmx::editor
{
	enum class PartKind
	{
		Vertices,
		Edges,
		Faces,
	};

	/// Which vertices, edges and faces of a mesh are selected in Edit Mode. What's hidden never is
	struct MeshParts
	{
		static constexpr std::uint32_t None = ~0u;

		/// A 1 for each that is
		std::vector<std::uint8_t> vertices;
		std::vector<std::uint8_t> edges;
		std::vector<std::uint8_t> faces;
		/// What's picked by hand. The others follow from it
		PartKind kind = PartKind::Vertices;
		/// Of that kind, the last one picked
		std::uint32_t active = None;

		/// None of a mesh's
		static MeshParts Of(const hammermesh::MeshData& mesh, PartKind kind);
		bool Fits(const hammermesh::MeshData& mesh) const;

		std::vector<std::uint8_t>& Own() { return kind == PartKind::Vertices ? vertices : kind == PartKind::Edges ? edges : faces; }
		const std::vector<std::uint8_t>& Own() const { return const_cast<MeshParts*>(this)->Own(); }
		std::size_t Count() const;
		bool Empty() const;

		/// Works the other kinds out from the picked one, as Blender does: an edge between two selected vertices is selected,
		/// and a face with all of them. Call it after changing Own
		void Follow(const hammermesh::MeshData& mesh);
		/// To another kind. Only what's whole in it stays, or with expand what touches it as well
		void SetKind(const hammermesh::MeshData& mesh, PartKind to, bool expand = false);

		void SetAll(const hammermesh::MeshData& mesh, bool selected);
		void Invert(const hammermesh::MeshData& mesh);
		/// The vertices of what's selected
		std::vector<std::uint32_t> Vertices() const;
		std::vector<std::uint32_t> Edges() const;
		std::vector<std::uint32_t> Faces() const;

		bool operator==(const MeshParts&) const = default;
	};
	using MeshPartsPtr = std::shared_ptr<const MeshParts>;
}
