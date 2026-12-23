#pragma once

#include "editor/object.h"

namespace gmx::editor
{
	/// Every face cut in as many as that many cuts across each edge make: squares in squares, triangles in triangles, and
	/// bigger polygons as their triangles. It looks as it did. Edges no face has stay whole
	MeshPtr SubdivideAll(const hammermesh::MeshData& mesh, int cuts);
}
