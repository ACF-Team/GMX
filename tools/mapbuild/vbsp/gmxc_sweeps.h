#pragma once

// gmxc: the map's curves sorted into what the game makes as it's played (the sweep lumps, gmxsweep.h) and what's baked
// into the map as meshes with their own light

#include "gmxc_curves.h"
#include "gmxsweep.h"

#include <cstdint>
#include <functional>
#include <string>

struct GmxcSweepHooks
{
	/// Whether a point lies on the ground
	std::function<bool( const DVector &point )> onGround;
	/// MATERIALS' index of a name
	std::function<std::uint32_t( const std::string &name )> material;
	/// Takes a mesh to bake
	std::function<void( const hammermesh::MeshData &mesh, bool collides )> bake;
};

/// Each curve whose geometry is made from its settings, a part at a time: one set to be lit from the ground, or left to
/// Auto and lying on it, goes to the sweep lumps, the rest to bake. bakeAll bakes them all. Curves with Hammer's own
/// geometry bake as they are. Lets go of what each is made from as it goes
void GmxcSortCurves( GmxcObjects &objects, bool bakeAll, const GmxcSweepHooks &hooks );

/// Quads the game makes with the sweeps of the cells they're in, without a lightmap of their own: four corners each,
/// from the left top clockwise seen from the front, each with its texel. material is MATERIALS' index. Flat rectangles
/// that aren't solid go as quad sets (gmxmap::SweepQuadSet), the rest as shapes
void GmxcAddSweepQuads( const std::vector<DVector> &corners, const std::vector<std::pair<double, double>> &texels, std::uint32_t material, bool collides );

/// A gmx_building_style, by name
struct GmxcBuildingStyle
{
	gmxmap::BuildingStyle record{};
	gmxmap::BuildingRoof roof = gmxmap::RoofFlat;
};

/// A mesh's faces as buildings the game makes, in the cells they're in. style: the style of a name
void GmxcAddBuildings( const hammermesh::Mesh &mesh, const std::function<const GmxcBuildingStyle *( const std::string &name )> &style );

/// The sweep lumps of what GmxcSortCurves kept for them, checked against the editor's geometry: the game's meshes of
/// them must come out where the editor's vertices are
gmxsweep::Data GmxcTakeSweeps();
