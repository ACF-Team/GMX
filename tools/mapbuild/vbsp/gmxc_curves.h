#pragma once

// gmxc: Hammer's mesh and curve objects, from the .meshes file beside the VMF

#include "dvector.h"
#include "hammer/curvegeometry.h"

#include <vector>

struct GmxcObjects
{
	std::vector<hammermesh::Mesh> meshes;
	/// Each with its geometry in baked: Hammer's, or made here from its settings when the file leaves that to the compilers
	std::vector<hammermesh::Curve> curves;
	/// By curve: its settings, and what the geometry made here is made from
	std::vector<curvegeometry::FileCurve> file;
};

/// <source>.meshes' objects, read the first time. Empty without the file
const GmxcObjects &GmxcMapObjects( const char *pszSource );
