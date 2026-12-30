#pragma once

// gmxc: curves with a liquid's material as lists for the liquid recipe (src/recipe/lua/liquid.lua): closed ones are lakes and
// seas, open ones rivers

#include "gmxc_curves.h"
#include "gmxmap.h"
#include "gmxrecipes.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

/// What a material is as a liquid's surface
struct GmxcLiquidMaterial
{
	/// MATERIALS: itself, and its $bottommaterial or none
	std::uint32_t surface = 0, under = 0;
	/// CONTENTS_WATER or CONTENTS_SLIME
	std::uint32_t contents = 0;
};

/// Takes the curves that are liquids out of the map's, before the others are made into geometry. material: false for one
/// that isn't a liquid's. Before the heightmaps are shaped: rivers have beds
void GmxcTakeLiquids( GmxcObjects &objects, const std::function<bool( const std::string &name, GmxcLiquidMaterial &out )> &material );
/// How far down they reach, once curves have moved the ground
void GmxcGroundLiquids();
/// The recipe with what was taken, and what runs into what. seas: SEAS. Nothing without any
void GmxcWriteLiquids( gmxrecipes::Writer &writer, const std::vector<gmxmap::Sea> &seas );
