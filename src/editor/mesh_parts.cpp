#include "editor/mesh_parts.h"

#include "editor/array_pages.h"
#include "editor/runs.h"

#include <algorithm>
#include <atomic>

namespace gmx::editor
{
	using hammermesh::MeshData;

	namespace
	{
		std::vector<std::uint32_t> Set(const std::vector<std::uint8_t>& flags)
		{
			std::vector<std::uint32_t> out;
			for (std::uint32_t i = 0; i < flags.size(); ++i)
			{
				if (flags[i])
					out.push_back(i);
			}
			return out;
		}

		constexpr std::size_t Run = 16384;

		/// fn(i) for each i under count, on several threads when there are many
		template <class Fn>
		void Each(std::size_t count, Fn&& fn)
		{
			ForEach(count, Run, Threads::All, fn);
		}

		/// From several threads
		void Put(std::uint8_t& flag, std::uint8_t to = 1) { std::atomic_ref(flag).store(to, std::memory_order_relaxed); }

		struct Reader
		{
			const MeshData& mesh;
			ArrayPages<hammermesh::EdgeVerts> edges{mesh.edges};
			ArrayPages<std::uint32_t> first{mesh.faceFirst}, size{mesh.faceSize}, vertices{mesh.cornerVerts}, sides{mesh.cornerEdges};
			/// Edges whose faces are all hidden. Empty when there are none
			std::vector<std::uint8_t> hiddenEdges;

			explicit Reader(const MeshData& mesh) : mesh(mesh)
			{
				if (mesh.hiddenFaces.empty())
					return;
				std::vector<std::uint8_t> shown(mesh.EdgeCount());
				hiddenEdges.resize(mesh.EdgeCount());
				Each(mesh.FaceCount(), [&](std::size_t face) {
					auto& to = mesh.FaceHidden(static_cast<std::uint32_t>(face)) ? hiddenEdges : shown;
					for (auto c = first[face]; c < first[face] + size[face]; ++c)
						Put(to[sides[c]]);
				});
				for (std::size_t e = 0; e < shown.size(); ++e)
					hiddenEdges[e] = hiddenEdges[e] && !shown[e];
			}

			bool EdgeHidden(std::size_t edge) const
			{
				return mesh.VertexHidden(edges[edge].a) || mesh.VertexHidden(edges[edge].b) || (!hiddenEdges.empty() && hiddenEdges[edge]);
			}

			/// Those with every corner's flag
			void Whole(std::vector<std::uint8_t>& faces, const ArrayPages<std::uint32_t>& corners, const std::vector<std::uint8_t>& flags) const
			{
				Each(faces.size(), [&](std::size_t face) {
					bool all = !mesh.FaceHidden(static_cast<std::uint32_t>(face));
					for (auto c = first[face], end = c + size[face]; all && c < end; ++c)
						all = flags[corners[c]] != 0;
					faces[face] = all;
				});
			}
		};
	}

	MeshParts MeshParts::Of(const MeshData& mesh, PartKind kind, std::uint8_t also)
	{
		MeshParts parts;
		parts.vertices.resize(mesh.VertexCount());
		parts.edges.resize(mesh.EdgeCount());
		parts.faces.resize(mesh.FaceCount());
		parts.kind = kind;
		parts.also = also;
		return parts;
	}

	bool MeshParts::Fits(const MeshData& mesh) const
	{
		return vertices.size() == mesh.VertexCount() && edges.size() == mesh.EdgeCount() && faces.size() == mesh.FaceCount();
	}

	std::size_t MeshParts::Count(PartKind of) const
	{
		return static_cast<std::size_t>(std::ranges::count_if(All(of), [](std::uint8_t flag) { return flag != 0; }));
	}

	void MeshParts::SetActive(PartKind of, std::uint32_t which)
	{
		active = of == kind ? which : None;
		otherActive = of == kind ? None : which;
		otherKind = of == kind ? PartKind::Edges : of;
	}

	bool MeshParts::Empty() const
	{
		return std::ranges::none_of(Own(), [](std::uint8_t flag) { return flag != 0; });
	}

	void MeshParts::Follow(const MeshData& mesh)
	{
		const Reader read(mesh);
		if (kind == PartKind::Vertices)
		{
			if (!mesh.hiddenVertices.empty())
				Each(vertices.size(), [&](std::size_t v) { vertices[v] = vertices[v] && !mesh.VertexHidden(static_cast<std::uint32_t>(v)); });
			Each(edges.size(), [&](std::size_t e) { edges[e] = vertices[read.edges[e].a] && vertices[read.edges[e].b] && !read.EdgeHidden(e); });
			read.Whole(faces, read.vertices, vertices);
		}
		else if (kind == PartKind::Edges)
		{
			std::ranges::fill(vertices, std::uint8_t(0));
			Each(edges.size(), [&](std::size_t e) {
				edges[e] = edges[e] && !read.EdgeHidden(e);
				if (!edges[e])
					return;
				Put(vertices[read.edges[e].a]);
				Put(vertices[read.edges[e].b]);
			});
			read.Whole(faces, read.sides, edges);
		}
		else
		{
			std::ranges::fill(vertices, std::uint8_t(0));
			std::ranges::fill(edges, std::uint8_t(0));
			Each(faces.size(), [&](std::size_t face) {
				faces[face] = faces[face] && !mesh.FaceHidden(static_cast<std::uint32_t>(face));
				if (!faces[face])
					return;
				for (auto c = read.first[face], end = c + read.size[face]; c < end; ++c)
				{
					Put(vertices[read.vertices[c]]);
					Put(edges[read.sides[c]]);
				}
			});
		}
		if (active != None && (active >= Own().size() || !Own()[active]))
			active = None;
		if (otherActive != None && (!Picks(otherKind) || otherActive >= All(otherKind).size() || !All(otherKind)[otherActive]))
			otherActive = None;
	}

	void MeshParts::SetKind(const MeshData& mesh, PartKind to, bool expand)
	{
		if (to == kind && !also)
			return;
		const Reader read(mesh);
		if (expand && to != kind && to == PartKind::Edges)
			Each(edges.size(), [&](std::size_t e) { edges[e] = vertices[read.edges[e].a] || vertices[read.edges[e].b]; });
		else if (expand && to != kind && to == PartKind::Faces)
		{
			// what an edge touches is less than what its ends do
			const bool byEdge = kind == PartKind::Edges;
			const auto& corners = byEdge ? read.sides : read.vertices;
			const auto& flags = byEdge ? edges : vertices;
			Each(faces.size(), [&](std::size_t face) {
				bool any = false;
				for (auto c = read.first[face], end = c + read.size[face]; !any && c < end; ++c)
					any = flags[corners[c]] != 0;
				faces[face] = any;
			});
		}
		else if (expand && to < kind)
		{
			// the other way only what's all surrounded stays
			if (kind == PartKind::Edges)
			{
				Each(edges.size(), [&](std::size_t e) {
					if (!edges[e])
						Put(vertices[read.edges[e].a], 0), Put(vertices[read.edges[e].b], 0);
				});
			}
			else
			{
				auto& flags = to == PartKind::Edges ? edges : vertices;
				const auto& corners = to == PartKind::Edges ? read.sides : read.vertices;
				Each(faces.size(), [&](std::size_t face) {
					for (auto c = read.first[face], end = c + read.size[face]; !faces[face] && c < end; ++c)
						Put(flags[corners[c]], 0);
				});
			}
		}
		const auto last = Active(to);
		kind = to;
		also = 0;
		SetActive(to, last);
		Follow(mesh);
	}

	void MeshParts::SetKinds(const MeshData& mesh, std::uint8_t kinds)
	{
		kinds &= 7;
		if (!kinds || kinds == Kinds())
			return;
		const auto was = active != None ? kind : otherKind;
		const auto last = Active(was);
		kind = kinds & 1 ? PartKind::Vertices : kinds & 2 ? PartKind::Edges : PartKind::Faces;
		also = static_cast<std::uint8_t>(kinds & ~Bit(kind));
		SetActive(was, last);
		if (!Picks(was))
			SetActive(kind, None);
		Follow(mesh);
	}

	void MeshParts::SetAll(const MeshData& mesh, bool selected)
	{
		std::ranges::fill(Own(), std::uint8_t(selected));
		Follow(mesh);
	}

	void MeshParts::Invert(const MeshData& mesh)
	{
		for (auto& flag : Own())
			flag = !flag;
		Follow(mesh);
	}

	std::vector<std::uint32_t> MeshParts::Vertices() const { return Set(vertices); }
	std::vector<std::uint32_t> MeshParts::Edges() const { return Set(edges); }
	std::vector<std::uint32_t> MeshParts::Faces() const { return Set(faces); }
}
