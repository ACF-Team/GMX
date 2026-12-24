#pragma once

// gmxc: meshes whose faces are buildings' outlines as lists for the building recipe (src/recipe/lua/building.lua), which
// the game makes them with

#include "gmxrecipes.h"
#include "gmxsweep.h"
#include "hammer/hammermesh.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

/// As the recipe has them
enum GmxcRoof : std::uint8_t
{
	GmxcRoofFlat = 0,
	GmxcRoofGabled = 1,
	GmxcRoofHipped = 2,
};

/// A gmx_building_style
struct GmxcBuildingStyle
{
	/// MATERIALS: the walls', the ground floor's or none, a flat roof's and a pitched one's, and a plain white one for far
	/// off. A wall's texture has a window a bay across and a storey down, and is plain at its top left corner
	std::uint32_t wall = 0, ground = gmxmap::NoIndex, roofFlat = 0, roofPitched = 0, flat = 0;
	/// World units
	float storeyHeight = 0, bayWidth = 0, parapet = 0, parapetWidth = 0, overhang = 0;
	/// A pitched roof's rise over its run, and the most it rises: past that it's flat on top
	float pitch = 0, roofRise = 0;
	/// World units per texel
	float roofScale = 0;
	/// Texels a bay and a storey are, and the bays across a texture
	float wallTexels[2] = {}, groundTexels[2] = {};
	int wallTiles = 1, groundTiles = 1;
	/// 0xFFRRGGBB, one a building
	std::vector<std::uint32_t> tints;
	/// The walls' and roofs' mean colour, linear
	std::uint32_t wallColour = 0, flatColour = 0, pitchedColour = 0;
	/// For buildings that don't say
	GmxcRoof roof = GmxcRoofFlat;
};

/// A mesh's faces, each in the sweep cell its middle's in. style: the style of a name
void GmxcAddBuildings( const hammermesh::Mesh &mesh, const std::function<const GmxcBuildingStyle *( const std::string &name )> &style );

/// Their floors to where curves moved the ground, their walls down to it. Between GmxcShapeHeightmaps and GmxcCompileHeightmaps
void GmxcGroundBuildings();

/// The recipe with what was added, and its squares for far off. sweeps: whose cells they're in
void GmxcWriteBuildings( gmxrecipes::Writer &writer, const gmxsweep::Data &sweeps );
