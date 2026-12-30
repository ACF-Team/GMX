#pragma once

#include "gmxrecipes.h"

// The recipes GMX comes with that build: their Lua and what their lists have. Shared rows are for whoever fills them in

namespace gmx::recipe
{
	/// lua/building.lua: outlines as buildings, and boxes for far off
	gmxrecipes::Recipe BuildingRecipe();
	/// By where they are in its lists
	enum BuildingShared
	{
		BuildingStyles,
		BuildingTints,
	};
	enum BuildingLists
	{
		BuildingCorners,
		Buildings,
		BuildingBoxes,
	};

	/// lua/surface.lua: flat pieces, walls and any other triangles
	gmxrecipes::Recipe SurfaceRecipe();
	enum SurfaceLists
	{
		SurfacePoints,
		SurfaceMappings,
		SurfacePieces,
		SurfaceFans,
		SurfaceCorners,
		SurfaceWalls,
		SurfaceLoose,
		SurfaceListCount,
	};
	/// A piece's kind
	enum SurfaceKind
	{
		/// Fans of a texture mapping
		SurfaceFlat,
		/// Upright, down from an edge
		SurfaceWall,
		/// Triangles of three corners each
		SurfaceOther,
	};

	/// lua/liquid.lua: lakes and seas, and rivers
	gmxrecipes::Recipe LiquidRecipe();
	enum LiquidShared
	{
		LiquidBodies,
		LiquidRings,
		LiquidCorners,
		LiquidRivers,
	};
	enum LiquidList
	{
		LiquidStretches,
		LiquidRows,
	};

	/// lua/panel.lua: rectangles on planes, never solid
	gmxrecipes::Recipe PanelRecipe();
	enum PanelLists
	{
		PanelPlanes,
		PanelQuads,
	};
}
