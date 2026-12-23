#pragma once

// gmxc: Hammer's mesh and curve objects, from the .meshes file beside the VMF

#include "dvector.h"
#include "gmxc_map.h"
#include "hammer/curvegeometry.h"

#include <vector>

struct GmxcObjects
{
	std::vector<gmxc::MapMesh> meshes;
	/// Each with its geometry in baked, unless the file leaves that to the compilers
	std::vector<hammermesh::Curve> curves;
	/// By curve, from GmxcResolveCurves: its settings, and what the geometry made from them is made from
	std::vector<curvegeometry::FileCurve> file;
	/// The file's own, until they're taken
	std::vector<hammermesh::Heightmap> heightmaps;
};

/// <source>.meshes' objects, read the first time. Empty without the file. What's done with can be let go
GmxcObjects &GmxcMapObjects( const char *pszSource );
/// The same ones, to fill in for a map without the file
GmxcObjects &GmxcOwnObjects();
/// Fills in file from curves
void GmxcResolveCurves( GmxcObjects &objects );
/// Its heightmaps, out of it: they're big
std::vector<hammermesh::Heightmap> GmxcTakeHeightmaps( const char *pszSource );
