#pragma once

#include "editor/edit_mesh.h"
#include "editor/mesh_parts.h"
#include "editor_qt/logic/operation.h"

#include <utility>

namespace gmx::editor
{
	/// A mesh to change, with what's selected in it marked
	EditMesh OpenMesh(const hammermesh::MeshData& mesh, const MeshParts& parts);
	/// The one in Edit Mode as it was before the operation. Faster when nothing changed it yet
	EditMesh OpenMesh(const Stage& stage);
	/// The mesh, and what's marked selected. kind is what's picked after, with the kinds picked beside it before
	std::pair<MeshPtr, MeshPartsPtr> CloseMesh(EditMesh& mesh, PartKind kind, const MeshParts* before = nullptr);
	/// Onto the stage, and what's marked selected. kind is what's picked after
	void PutMesh(Stage& stage, EditMesh& mesh, PartKind kind);
	inline void PutMesh(Stage& stage, EditMesh& mesh) { PutMesh(stage, mesh, stage.partsBefore->kind); }
}
