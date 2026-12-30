#pragma once

// gmxc: Hammer's heightmap objects compiled into HEIGHTMAPS and HEIGHTMAP_CHUNKS

#include "gmxmaplib.h"

#include "gmx/liquid/area.h"
#include "gmx/liquid/river.h"

#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

using GmxcKeys = std::vector<std::pair<std::string, std::string>>;

struct GmxcHeightmaps
{
	std::vector<gmxmap::Heightmap> heightmaps;
	/// MATERIALS, each heightmap's
	std::vector<std::vector<std::uint32_t>> slots;
	std::vector<gmxmap::HeightmapChunk> chunks;
	gmxmap::Bytes heightmapLump;
	gmxmap::Bytes chunkLump;
};

/// A heightmap object from the VMF: its keys, and each of its layers'
void GmxcAddHeightmap( const GmxcKeys &keys, const std::vector<GmxcKeys> &layers );

/// A slot material's look, for the blend materials: its $basetexture, size and $surfaceprop. False when it isn't there
using GmxcMaterialLook = std::function<bool( const std::string &material, std::string &baseTexture, int &width, int &height, std::string &surfaceProp )>;

/// A Lightmapped_4WayBlend material for each way of drawing up to gmxmap::BlendSlots of a heightmap's slots together
/// (gmxmap::BlendMaterialName), handed to pack as its path in the game and its text
void GmxcHeightmapMaterials( const char *pszMap, const GmxcMaterialLook &look, const std::function<void( const std::string &path, const std::string &text )> &pack );

/// Reads the heightmaps the VMF had with their heights from <source>.meshes, for GmxcOnGround until they're compiled
void GmxcLoadHeightmaps( const char *pszSource );

/// A river's bed, taken out of the ground when they're shaped. Raise: and the ground brought up where it's lower than the
/// banks. A depth of 0 leaves it all as it is
void GmxcAddBed( std::vector<gmx::liquid::RiverRow> rows, bool raise );
/// A lake's
void GmxcAddBed( const gmx::liquid::Area &area, double height, double depth, bool raise );
/// Moves their ground to the curves that shape it and takes the beds out of it, once GmxcResolveCurves has been
void GmxcShapeHeightmaps( const char *pszSource );

/// Whether a point lies on a heightmap's ground: a little over it or under it, or in a cut the ground has along a curve.
/// Between GmxcShapeHeightmaps and GmxcCompileHeightmaps
bool GmxcOnGround( const class DVector &point );

/// How far up the curves moved the ground a point stood on, 0 for one that stood on none. Between the same two
double GmxcGroundMoved( const class DVector &point );
/// How high the ground is at x and y once curves have moved it. False without any
bool GmxcGroundAt( double x, double y, double &height );
/// The lowest there is of it in an area. False without any
bool GmxcLowestGround( const gmx::liquid::Area &area, double &height );
/// How far apart its points are there, 0 without any
double GmxcGroundStep( double x, double y );

/// The heightmaps compiled. materialIndex gives MATERIALS' index of a name
void GmxcCompileHeightmaps( const char *pszSource, double tileSize, const std::function<std::uint32_t( const std::string & )> &materialIndex,
	GmxcHeightmaps &out );
