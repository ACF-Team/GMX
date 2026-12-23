#include "recipe_input.h"

#include "recipe/build.h"
#include "recipe/building_lists.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

// What the game makes of a map's squares: buildings nobody would draw, and blocks that aren't what was packed. Whatever
// comes in, what comes out is sound, and the same without LuaJIT's compiler

namespace recipe = gmx::recipe;

namespace
{
	constexpr std::uint32_t Materials = 4;

	void CheckSound(const gmxsweep::Cell& cell)
	{
		for (const auto& vertex : cell.vertices)
		{
			for (const float v : {vertex.position[0], vertex.position[1], vertex.position[2], vertex.uv[0], vertex.uv[1]})
			{
				if (!std::isfinite(v))
					std::abort();
			}
		}
		for (const auto& part : cell.parts)
		{
			if (part.material >= Materials || part.indices.size() % 3)
				std::abort();
			for (const auto i : part.indices)
			{
				if (i >= cell.vertices.size())
					std::abort();
			}
		}
	}

	bool Same(const gmxsweep::Cell& a, const gmxsweep::Cell& b)
	{
		if (a.vertices.size() != b.vertices.size() || a.parts.size() != b.parts.size())
			return false;
		for (std::size_t p = 0; p < a.parts.size(); ++p)
		{
			if (a.parts[p].material != b.parts[p].material || a.parts[p].collides != b.parts[p].collides || a.parts[p].indices != b.parts[p].indices)
				return false;
		}
		return a.vertices.empty() || std::memcmp(a.vertices.data(), b.vertices.data(), a.vertices.size() * sizeof(a.vertices[0])) == 0;
	}

	recipe::Builder& BuilderOf(bool compiled)
	{
		static recipe::Builder* const builders[2] = {new recipe::Builder(BuildingRecipe(40.0, 24.0), Materials), new recipe::Builder(BuildingRecipe(40.0, 24.0), Materials)};
		builders[0]->limits.compile = false;
		for (auto* builder : builders)
			builder->limits.seconds = 20.0;
		return *builders[compiled];
	}
}

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size)
{
	static const gmxrecipes::Recipe building = BuildingRecipe(40.0, 24.0);
	Choices choices(data, size);
	std::vector<std::uint8_t> block;
	const int way = choices.Below(4);
	if (way == 0 && size > 1)
		block.assign(data + 1, data + size);
	else
	{
		std::vector<gmxlists::Rows> rows(3);
		const auto number = [&](double low, double high) {
			const double v = choices.OneIn(12) ? choices.Wild() : std::floor(choices.Between(low, high));
			return std::abs(v) < 1e15 ? v : 0.0;
		};
		for (int b = 0, count = choices.Below(12); b < count; ++b)
		{
			const int corners = choices.OneIn(10) ? choices.Below(4) : 3 + choices.Below(choices.OneIn(8) ? 60 : 9);
			const double x = choices.Between(0.0, 16384.0), y = choices.Between(0.0, 16384.0), wide = choices.OneIn(4) ? 20.0 : 900.0;
			for (int k = 0; k < corners; ++k)
			{
				// round it, or anywhere
				const double turn = k * 6.2831853 / corners, by = choices.OneIn(3) ? choices.Between(-1.0, 1.0) : 1.0;
				rows[0].Add({number(x + std::cos(turn) * wide * by - 1.0, x + std::cos(turn) * wide * by + 1.0), number(y + std::sin(turn) * wide * by - 1.0, y + std::sin(turn) * wide * by + 1.0)});
			}
			// now and then more or fewer corners than there are
			rows[1].Add({static_cast<double>(corners + (choices.OneIn(20) ? choices.Below(9) - 4 : 0)), 0.0, number(-50.0, 50.0), number(0.0, 100.0), number(0.0, 2000.0),
				static_cast<double>(choices.Below(4)), number(0.0, 4294967295.0)});
		}
		for (int b = 0, count = choices.Below(6); b < count; ++b)
			rows[2].Add({number(0, 65536), number(0, 65536), number(-500, 500), number(1, 4000), number(1, 4000), number(1, 4000), number(0, 256), number(0, 260), number(0, 4294967295.0),
				number(0, 4294967295.0)});
		block = gmxlists::Pack(building.lists, rows);
		for (int k = way == 1 ? 1 + choices.Below(5) : 0; k > 0 && !block.empty(); --k)
			block[static_cast<std::size_t>(choices.Between(0.0, static_cast<double>(block.size()) - 0.01))] = static_cast<std::uint8_t>(choices.Below(256));
	}
	for (const auto detail : {recipe::Detail::Near, recipe::Detail::Plain, recipe::Detail::Far})
	{
		gmxsweep::Cell cells[2];
		std::string errors[2];
		bool made[2];
		for (int i = 0; i < 2; ++i)
		{
			made[i] = BuilderOf(i != 0).Build(block, 3, detail, cells[i], errors[i]);
			CheckSound(cells[i]);
			if (!made[i] && (!cells[i].vertices.empty() || !cells[i].parts.empty()))
				std::abort();
		}
		if (made[0] != made[1] || !Same(cells[0], cells[1]))
		{
			std::fprintf(stderr, "compiled and not compiled differ: '%s' '%s'\n", errors[0].c_str(), errors[1].c_str());
			std::abort();
		}
	}
	return 0;
}
