#pragma once

#include "editor/face_cuts.h"
#include "editor/mesh_tree.h"

#include <functional>
#include <vector>

namespace gmx::editor
{
	/// One straight cut as it's drawn over a view
	struct KnifeLine
	{
		/// Nothing for beside the mesh, with a point there
		MeshPlace from, to;
		/// What it's looked at from
		Eye eye;
		/// Through what's hidden as well
		bool through = false;
		/// How long half a pixel is at a place. Vertices as near are on the line
		std::function<double(const math::Vector3d& at)> near;
	};
	/// What it cuts of each face, for CutFaces. The tree is the mesh's, whose faces, edges and vertices have the same numbers.
	/// Hidden parts stay whole
	std::vector<FaceCut> CutsAlong(const EditMesh& mesh, const MeshTree& tree, const hammermesh::MeshData& data, const KnifeLine& line);
}
