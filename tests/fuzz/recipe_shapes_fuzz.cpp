#include "recipe_input.h"
#include "recipe/triangles.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>

// Polygons that cross and touch themselves, slivers and holes in holes. Triangles cover them and none is turned over

namespace recipe = gmx::recipe;
using namespace Clipper2Lib;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size)
{
	Choices choices(data, size);
	Paths64 rings;
	for (int r = 0, count = 1 + choices.Below(7); r < count; ++r)
	{
		Path64 ring;
		const int corners = 3 + choices.Below(choices.OneIn(9) ? 60 : 14);
		const std::int64_t grid = choices.OneIn(3) ? 1024 : choices.OneIn(2) ? 1 : 51200;
		const double wide = choices.OneIn(4) ? 40.0 : 2500.0;
		for (int i = 0; i < corners; ++i)
		{
			const auto x = static_cast<std::int64_t>(choices.Between(-wide, wide) * 1024.0), y = static_cast<std::int64_t>(choices.Between(-wide, wide) * 1024.0);
			ring.push_back(Point64(x / grid * grid, y / grid * grid));
		}
		rings.push_back(ring);
	}
	rings = Union(rings, choices.OneIn(2) ? FillRule::NonZero : FillRule::EvenOdd);
	recipe::Budget budget(std::int64_t{1} << 30);
	recipe::Triangles triangles;
	if (!recipe::Triangulate(rings, {}, budget, triangles))
		return 0;
	double covered = 0.0;
	for (const auto& t : triangles)
	{
		const auto turn = recipe::Turn(t[0], t[1], t[2]);
		if (turn < 0)
			std::abort();
		covered += static_cast<double>(turn) * 0.5;
	}
	const double area = Area(rings);
	if (std::abs(covered - area) > area * 1e-4 + 30.0 * 1024.0 * 1024.0)
	{
		std::fprintf(stderr, "covered %.0f of %.0f\n", covered / 1048576.0, area / 1048576.0);
		std::abort();
	}
	return 0;
}
