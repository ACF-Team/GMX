#include "editor_qt/logic/mesh_tool.h"

#include "editor_qt/logic/editor.h"

namespace gmx::editor
{
	namespace
	{
		// each kind as it is: what follows from what was worked out already
		EditMesh Marked(EditMesh mesh, const MeshParts& parts)
		{
			for (const auto v : parts.Vertices())
				mesh.SelectVertex(v, true);
			for (const auto e : parts.Edges())
				mesh.SelectEdge(e, true);
			for (const auto f : parts.Faces())
				mesh.SelectFace(f, true);
			return mesh;
		}
	}

	EditMesh OpenMesh(const hammermesh::MeshData& mesh, const MeshParts& parts) { return Marked(EditMesh::From(mesh), parts); }

	EditMesh OpenMesh(const Stage& stage)
	{
		const auto mesh = stage.Mesh();
		if (mesh == stage.editor.EditedMesh())
			return Marked(*stage.editor.EditMeshOf(), *stage.partsBefore);
		return OpenMesh(*mesh, *stage.partsBefore);
	}

	std::pair<MeshPtr, MeshPartsPtr> CloseMesh(EditMesh& mesh, PartKind kind)
	{
		EditMesh::Maps maps;
		auto data = std::make_shared<hammermesh::MeshData>(mesh.To(&maps, EditMesh::Corners::Kept));
		auto parts = MeshParts::Of(*data, kind);
		const auto take = [](auto& flags, const auto& map, auto&& selected) {
			for (std::uint32_t i = 0; i < flags.size(); ++i)
				flags[i] = selected(map.Old(i));
		};
		if (kind == PartKind::Vertices)
			take(parts.vertices, maps.vertices, [&](std::uint32_t v) { return mesh.VertexSelected(v); });
		else if (kind == PartKind::Edges)
			take(parts.edges, maps.edges, [&](std::uint32_t e) { return mesh.EdgeSelected(e); });
		else
			take(parts.faces, maps.faces, [&](std::uint32_t f) { return mesh.FaceSelected(f); });
		parts.Follow(*data);
		return {std::move(data), std::make_shared<const MeshParts>(std::move(parts))};
	}

	void PutMesh(Stage& stage, EditMesh& mesh, PartKind kind)
	{
		auto [data, parts] = CloseMesh(mesh, kind);
		// the kinds picked beside it stay on
		if (stage.partsBefore && stage.partsBefore->Picks(kind))
		{
			auto more = *parts;
			more.SetKinds(*data, stage.partsBefore->Kinds());
			parts = std::make_shared<const MeshParts>(std::move(more));
		}
		stage.SetMesh(std::move(data), std::move(parts));
	}
}
