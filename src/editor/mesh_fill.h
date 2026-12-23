#pragma once

#include "editor/edit_mesh.h"

#include <cstdint>
#include <span>
#include <utility>
#include <vector>

namespace gmx::editor
{
	/// Edges one after another
	struct EdgeChain
	{
		std::vector<std::uint32_t> vertices;
		/// Back to its start
		bool closed = false;
	};
	/// Edges joined up. They stop at vertices more than two of them share
	std::vector<EdgeChain> ChainsOf(const EditMesh& mesh, std::span<const std::uint32_t> edges);

	// All of these are for what's selected, and false when they made nothing. What's made and has no faces beside it to go by
	// has its front towards facing

	/// Blender's F: an edge between two vertices, a face from edges and vertices, or faces made one. From one edge
	/// at a hole's border the next face along it
	bool MakeEdgeFace(EditMesh& mesh, const math::Vector3d& facing);
	/// Triangles inside closed edges, with those inside of them left out
	bool FillEdges(EditMesh& mesh, bool beauty, const math::Vector3d& facing);

	struct GridShape
	{
		/// Edges along one of its sides
		int span = 1;
		/// Where its first corner is
		int offset = 0;
	};
	/// The one with the sharpest corners. A span of 0 when there's no closed row of edges with an even number of them
	GridShape GridFor(const EditMesh& mesh);
	/// Squares inside closed edges
	bool FillGrid(EditMesh& mesh, const GridShape& shape, const math::Vector3d& facing);

	struct BridgeShape
	{
		enum class Connect
		{
			/// Each to the next one
			Open,
			/// And the last to the first
			Closed,
			Pairs,
		};
		Connect connect = Connect::Open;
		int twist = 0;
		int cuts = 0;
		/// Bends out of both ends, 0 for straight
		double smoothness = 1.0;
		bool merge = false;
		double mergeAt = 0.5;
	};
	/// Faces between rows of edges. Selected faces go, and their borders are joined
	bool Bridge(EditMesh& mesh, const BridgeShape& shape);
}
