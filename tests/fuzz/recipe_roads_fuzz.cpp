#include "recipe_input.h"

#include <cstdio>
#include <cstdlib>
#include <string>

// Junctions of any roads: a map can have them anywhere and any way round. What comes out is sound and the same without
// LuaJIT's compiler

namespace recipe = gmx::recipe;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size)
{
	Choices choices(data, size);
	TestRoads roads;
	const bool wild = choices.OneIn(2), both = choices.OneIn(4);
	AddRoads(choices, roads, wild);
	recipe::Limits limits;
	limits.seconds = 15.0;
	limits.stepBytes = std::int64_t{1} << 30;
	limits.luaBytes = std::size_t{256} << 20;
	double sums[2] = {};
	for (int i = 0; i < (both ? 2 : 1); ++i)
	{
		limits.compile = i == 0;
		std::vector<curvegeometry::CurveJoins> joins;
		std::string error;
		if (!recipe::Decide(roads.curves, recipe::JunctionScripts(), recipe::JunctionFunctions(), limits, joins, error))
		{
			std::fprintf(stderr, "junctions: %s\n", error.c_str());
			std::abort();
		}
		sums[i] = SumOf(joins);
	}
	if (both && sums[0] != sums[1])
	{
		std::fprintf(stderr, "compiled and not compiled differ\n");
		std::abort();
	}
	return 0;
}
