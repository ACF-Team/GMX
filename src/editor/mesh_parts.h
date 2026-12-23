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
		/// Other kinds picked at the same time, a Bit each. Only ones after kind: picking an edge picks its vertices
		std::uint8_t also = 0;
		/// The last one picked when it's of one of those, and its kind. active is None then
		std::uint32_t otherActive = None;
		PartKind otherKind = PartKind::Edges;

		/// Vertices picked one after another, the first one first
		std::vector<std::uint32_t> order;

		/// None of a mesh's
		static MeshParts Of(const hammermesh::MeshData& mesh, PartKind kind, std::uint8_t also = 0);
		bool Fits(const hammermesh::MeshData& mesh) const;

		std::vector<std::uint8_t>& Own() { return All(kind); }
		const std::vector<std::uint8_t>& Own() const { return All(kind); }
		static std::uint8_t Bit(PartKind of) { return static_cast<std::uint8_t>(1u << static_cast<unsigned>(of)); }
		bool Picks(PartKind of) const { return of == kind || (also & Bit(of)); }
		/// kind and also, a Bit each
		std::uint8_t Kinds() const { return also | Bit(kind); }
		std::vector<std::uint8_t>& All(PartKind of) { return of == PartKind::Vertices ? vertices : of == PartKind::Edges ? edges : faces; }
		const std::vector<std::uint8_t>& All(PartKind of) const { return const_cast<MeshParts*>(this)->All(of); }
		/// The last one picked of a kind, or None
		std::uint32_t Active(PartKind of) const { return of == kind ? active : of == otherKind ? otherActive : None; }
		void SetActive(PartKind of, std::uint32_t which);

		std::size_t Count() const { return Count(kind); }
		std::size_t Count(PartKind of) const;
		bool Empty() const;

		/// Works the other kinds out from the picked one, as Blender does: an edge between two selected vertices is selected,
		/// and a face with all of them. Call it after changing Own
		void Follow(const hammermesh::MeshData& mesh);
		/// To another kind. Only what's whole in it stays. With expand what touches it as well, or back to a
		/// smaller kind only what's surrounded
		void SetKind(const hammermesh::MeshData& mesh, PartKind to, bool expand = false);
		/// To several, a Bit each. Nothing for none
		void SetKinds(const hammermesh::MeshData& mesh, std::uint8_t kinds);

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
