#pragma once

#include "recipe/builtin.h"

/// The building recipe with one style, for tests: walls of material 0, a flat roof's 1, a pitched one's 2, far off 3
inline gmxrecipes::Recipe OneStyle(double parapet = 0.0, double overhang = 0.0)
{
	auto recipe = gmx::recipe::BuildingRecipe();
	recipe.sharedRows[gmx::recipe::BuildingStyles].Add({0, -1, 1, 2, 3, 160, 200, parapet, 10, overhang, 0.5, 260, 0.5, 256, 256, 0, 0, 4, 4, 0, 0, 0xFF808080, 0xFF404040, 0xFF604040});
	recipe.sharedRows[gmx::recipe::BuildingTints].Add({0xFFFFFFFF});
	return recipe;
}
