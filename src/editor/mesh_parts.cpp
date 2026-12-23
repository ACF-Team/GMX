#include "editor/mesh_parts.h"

#include <algorithm>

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

		bool EdgeHidden(const MeshData& mesh, std::uint32_t edge)
		{
			return mesh.VertexHidden(mesh.edges[edge].a) || mesh.VertexHidden(mesh.edges[edge].b);
		}

		/// fn(first corner, how many) for each face that isn't hidden, else its flag is cleared
		template <class Fn>
		void FacesOf(const MeshData& mesh, std::vector<std::uint8_t>& faces, Fn&& fn)
		{
			for (std::uint32_t face = 0; face < mesh.FaceCount(); ++face)
				faces[face] = !mesh.FaceHidden(face) && fn(mesh.FaceStart(face), mesh.FaceSize(face));
		}
	}

	MeshParts MeshParts::Of(const MeshData& mesh, PartKind kind)
	{
		MeshParts parts;
		parts.vertices.resize(mesh.VertexCount());
		parts.edges.resize(mesh.EdgeCount());
		parts.faces.resize(mesh.FaceCount());
		parts.kind = kind;
		return parts;
	}

	bool MeshParts::Fits(const MeshData& mesh) const
	{
		return vertices.size() == mesh.VertexCount() && edges.size() == mesh.EdgeCount() && faces.size() == mesh.FaceCount();
	}

	std::size_t MeshParts::Count() const
	{
		return static_cast<std::size_t>(std::ranges::count_if(Own(), [](std::uint8_t flag) { return flag != 0; }));
	}

	bool MeshParts::Empty() const
	{
		return std::ranges::none_of(Own(), [](std::uint8_t flag) { return flag != 0; });
	}

	void MeshParts::Follow(const MeshData& mesh)
	{
		if (kind == PartKind::Vertices)
		{
			for (std::uint32_t v = 0; v < vertices.size(); ++v)
				vertices[v] = vertices[v] && !mesh.VertexHidden(v);
			for (std::uint32_t e = 0; e < edges.size(); ++e)
				edges[e] = vertices[mesh.edges[e].a] && vertices[mesh.edges[e].b];
			FacesOf(mesh, faces, [&](std::uint32_t first, std::uint32_t count) {
				for (auto c = first; c < first + count; ++c)
				{
					if (!vertices[mesh.cornerVerts[c]])
						return false;
				}
				return true;
			});
		}
		else if (kind == PartKind::Edges)
		{
			std::ranges::fill(vertices, std::uint8_t(0));
			for (std::uint32_t e = 0; e < edges.size(); ++e)
			{
				edges[e] = edges[e] && !EdgeHidden(mesh, e);
				if (edges[e])
					vertices[mesh.edges[e].a] = vertices[mesh.edges[e].b] = 1;
			}
			FacesOf(mesh, faces, [&](std::uint32_t first, std::uint32_t count) {
				for (auto c = first; c < first + count; ++c)
				{
					if (!edges[mesh.cornerEdges[c]])
						return false;
				}
				return true;
			});
		}
		else
		{
			std::ranges::fill(vertices, std::uint8_t(0));
			std::ranges::fill(edges, std::uint8_t(0));
			for (std::uint32_t face = 0; face < faces.size(); ++face)
			{
				faces[face] = faces[face] && !mesh.FaceHidden(face);
				if (!faces[face])
					continue;
				const auto first = mesh.FaceStart(face);
				for (auto c = first; c < first + mesh.FaceSize(face); ++c)
					vertices[mesh.cornerVerts[c]] = edges[mesh.cornerEdges[c]] = 1;
			}
		}
		if (active != None && (active >= Own().size() || !Own()[active]))
			active = None;
	}

	void MeshParts::SetKind(const MeshData& mesh, PartKind to, bool expand)
	{
		if (to == kind)
			return;
		if (expand && to == PartKind::Edges)
		{
			for (std::uint32_t e = 0; e < edges.size(); ++e)
				edges[e] = vertices[mesh.edges[e].a] || vertices[mesh.edges[e].b];
		}
		else if (expand && to == PartKind::Faces)
		{
			FacesOf(mesh, faces, [&](std::uint32_t first, std::uint32_t count) {
				for (auto c = first; c < first + count; ++c)
				{
					if (vertices[mesh.cornerVerts[c]])
						return true;
				}
				return false;
			});
		}
		kind = to;
		active = None;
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
