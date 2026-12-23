#pragma once

#include "gmxrecipes.h"
#include "recipe/embedded.h"

#include <cstdint>
#include <vector>

/// The building recipe with one style, for tests: walls of material 0, a flat roof's 1, a pitched one's 2, far off 3
inline gmxrecipes::Recipe BuildingRecipe(double parapet = 0.0, double overhang = 0.0)
{
	using gmxlists::Kind;
	gmxrecipes::Recipe recipe;
	recipe.name = "building";
	recipe.text.assign(gmx::recipe::embedded::building, gmx::recipe::embedded::buildingSize);
	std::vector<gmxlists::Column> style;
	for (const char* name : {"wall", "shop", "roofflat", "roofpitched", "flat"})
		style.push_back({name, Kind::Material});
	for (const char* name : {"storeyheight", "baywidth", "parapet", "overhang", "pitch", "roofscale", "wallu", "wallv", "shopu", "shopv"})
		style.push_back({name, Kind::Float});
	for (const char* name : {"walltiles", "shoptiles", "tintfirst", "tintcount", "wallcolour", "flatcolour", "pitchedcolour"})
		style.push_back({name});
	style[17] = {"tintfirst", Kind::Row, 1.0f, 1};
	recipe.shared = {{"styles", style}, {"tints", {{"colour"}}}};
	recipe.lists = {
		{"corners", {{"x"}, {"y"}}},
		{"buildings", {{"count"}, {"style", Kind::SharedRow}, {"ground"}, {"floor"}, {"eave"}, {"roof"}, {"seed"}}},
		{"boxes", {{"x"}, {"y"}, {"bottom"}, {"height"}, {"halflong"}, {"halfshort"}, {"turn"}, {"rise"}, {"wall"}, {"roof"}}},
	};
	recipe.sharedRows.resize(2);
	recipe.sharedRows[0].Add({0, -1, 1, 2, 3, 160, 200, parapet, overhang, 0.5, 0.5, 256, 256, 0, 0, 4, 4, 0, 0, 0xFF808080, 0xFF404040, 0xFF604040});
	recipe.sharedRows[1].Add({0xFFFFFFFF});
	return recipe;
}
