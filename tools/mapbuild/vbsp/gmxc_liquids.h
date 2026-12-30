#pragma once

// gmxc: closed curves with a liquid's material, lakes and seas, as lists for the liquid recipe (src/recipe/lua/liquid.lua)

#include "gmxc_curves.h"
#include "gmxrecipes.h"

#include <cstdint>
#include <functional>
#include <string>

/// What a material is as a liquid's surface
struct GmxcLiquidMaterial
{
	/// MATERIALS: itself, and its $bottommaterial or none
	std::uint32_t surface = 0, under = 0;
	/// CONTENTS_WATER or CONTENTS_SLIME
	std::uint32_t contents = 0;
};

/// Takes the curves that are liquids out of the map's, before the others are made into geometry. material: false for one
/// that isn't a liquid's
void GmxcTakeLiquids( GmxcObjects &objects, const std::function<bool( const std::string &name, GmxcLiquidMaterial &out )> &material );
/// How far down they reach, once curves have moved the ground
void GmxcGroundLiquids();
/// The recipe with what was taken. Nothing without any
void GmxcWriteLiquids( gmxrecipes::Writer &writer );
