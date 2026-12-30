#include "recipe_cells.h"
#include "recipe_input.h"

#include "gmx/level/recipes.h"
#include "gmx/liquid/join.h"
#include "gmxmaplib.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

// A map's recipe lumps with some of their bytes changed: each is refused, or its squares come out sound

namespace
{
	struct Lumps
	{
		std::vector<std::string> strings;
		gmxrecipes::Lumps lumps;
	};

	/// Every recipe in two near squares and a far one, two rows in each list
	const Lumps& Whole()
	{
		static const Lumps whole = [] {
			Lumps made;
			gmxrecipes::Writer writer(
				[&](const std::string& text) {
					made.strings.push_back(text);
					return static_cast<std::uint32_t>(made.strings.size()) - 1;
				},
				1);
			for (const auto& recipe : Recipes())
			{
				std::vector<gmxlists::Rows> rows(recipe.lists.size());
				for (std::size_t l = 0; l < rows.size(); ++l)
				{
					for (int i = 0; i < 2; ++i)
					{
						std::vector<double> row;
						for (const auto& column : recipe.lists[l].columns)
							row.push_back(column.kind == gmxlists::Kind::Row || column.kind == gmxlists::Kind::SharedRow ? 0.0 : 1.0 + i);
						rows[l].count++;
						rows[l].values.insert(rows[l].values.end(), row.begin(), row.end());
					}
				}
				const auto block = gmxlists::Pack(recipe.lists, rows);
				gmxmap::RecipeCell cell{};
				cell.recipe = writer.Add(recipe);
				for (const auto& [level, x] : {std::pair{0, 0}, {0, 1}, {3, 0}})
				{
					cell.level = static_cast<std::uint32_t>(level);
					cell.index[0] = x;
					writer.AddCell(cell, writer.Compress(block), block.size());
				}
			}
			made.lumps = writer.Take();
			return made;
		}();
		return whole;
	}
}

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size)
{
	Choices choices(data, size);
	auto lumps = Whole().lumps;
	const auto place = [&](std::size_t count) { return std::min(count - 1, static_cast<std::size_t>(choices.Between(0.0, static_cast<double>(count)))); };
	for (int e = 0, count = 1 + choices.Below(6); e < count; ++e)
	{
		const int which = choices.Below(10);
		auto& bytes = which < 3 ? lumps.recipes : which < 5 ? lumps.lists : which < 8 ? lumps.cells : which < 9 ? lumps.data : lumps.text;
		if (bytes.empty())
			continue;
		if (choices.OneIn(20))
			bytes.resize(place(bytes.size()));
		else if (&bytes == &lumps.text || &bytes == &lumps.data || choices.OneIn(3))
			bytes[place(bytes.size())] = static_cast<std::uint8_t>(choices.Below(256));
		else if (bytes.size() >= 4)
		{
			// a whole number, small, large or whatever a float has
			std::uint32_t value = static_cast<std::uint32_t>(choices.Below(12));
			if (choices.OneIn(3))
				value = 0u - value;
			else if (choices.OneIn(3))
			{
				const auto wild = static_cast<float>(choices.Wild());
				std::memcpy(&value, &wild, sizeof(value));
			}
			std::memcpy(bytes.data() + place(bytes.size() / 4) * 4, &value, sizeof(value));
		}
	}

	gmx::level::Recipes::Lumps read;
	if (lumps.recipes.size() % sizeof(gmxmap::Recipe) || lumps.cells.size() % sizeof(gmxmap::RecipeCell))
		return 0;
	read.recipes = gmxmap::RecordsOf<gmxmap::Recipe>(lumps.recipes);
	read.cells = gmxmap::RecordsOf<gmxmap::RecipeCell>(lumps.cells);
	read.text = lumps.text;
	read.lists = lumps.lists;
	read.read = [&](std::uint64_t offset, std::size_t length, std::vector<std::uint8_t>& out) {
		if (offset > lumps.data.size() || length > lumps.data.size() - offset)
			return false;
		out.assign(lumps.data.begin() + static_cast<std::ptrdiff_t>(offset), lumps.data.begin() + static_cast<std::ptrdiff_t>(offset + length));
		return true;
	};
	gmx::level::Recipes recipes;
	std::string error;
	if (!recipes.Load(std::move(read), Whole().strings, std::vector<gmxmap::Material>(Materials), error))
		return 0;
	for (const auto material : recipes.Materials())
	{
		if (material >= Materials)
			std::abort();
	}
	gmx::recipe::Liquids liquids;
	recipes.Whole(liquids);
	std::vector<std::vector<gmx::liquid::Area::Ring>> rings(liquids.bodies.size());
	for (const auto& ring : liquids.rings)
		rings.at(ring.body).emplace_back(liquids.corners.begin() + ring.cornerFirst, liquids.corners.begin() + ring.cornerFirst + ring.cornerCount);
	std::vector<gmx::liquid::Area> areas;
	areas.reserve(rings.size());
	std::vector<gmx::liquid::Outlined> outlined;
	for (std::size_t b = 0; b < rings.size(); ++b)
	{
		gmxmap::Sea sea{};
		sea.surface = liquids.bodies[b].height;
		sea.bottom = sea.surface - liquids.bodies[b].depth;
		auto& area = areas.emplace_back(sea, rings[b]);
		area.body = static_cast<std::uint32_t>(b);
		for (const auto& piece : area.In(-1e4, -1e4, 1e4, 1e4))
		{
			for (const auto& corner : piece)
			{
				if (!(std::abs(corner[0]) <= 1e4 && std::abs(corner[1]) <= 1e4))
					std::abort();
			}
		}
		outlined.push_back({&area, std::move(rings[b])});
	}
	std::vector<gmx::liquid::Part> parts;
	for (auto& square : recipes.Surfaces())
		parts.push_back(std::move(square.surface));
	std::vector<int> order;
	gmx::liquid::Join(parts, outlined, liquids.bodies.size(), [](double x, double, double z, double& height) { return height = z + std::remainder(x, 900.0), true; }, order);
	for (const auto& seam : gmx::liquid::Between(outlined, liquids.bodies, {-1e4, -1e4}, {1e4, 1e4}))
		CheckSound(seam.near, liquids.bodies.size());
	for (const auto& part : parts)
	{
		CheckSound(part.near, liquids.bodies.size());
		CheckSound(part.far, liquids.bodies.size());
		const gmx::liquid::Surface surface(part.corner, part.near);
		std::vector<std::uint32_t> triangles;
		surface.Near(-1e4, -1e4, 1e4, 1e4, triangles);
		for (double at = -16000.0; at < 34000.0; at += 700.0)
		{
			if (gmx::liquid::Place place; surface.At(at, at * 0.7, 0.0, place) && (!std::isfinite(place.surface) || place.body >= liquids.bodies.size()))
				std::abort();
		}
	}
	gmxsweep::Cell cell;
	recipes.Add(0, 0, 0, 0.0, 3, gmx::recipe::Detail::Near, cell);
	recipes.Add(0, 1, 0, 0.0, 3, gmx::recipe::Detail::Far, cell, 1);
	for (const auto& [level, x, y] : recipes.FarSquares())
		recipes.Add(level, x, y, 0.0, 3, gmx::recipe::Detail::Far, cell, level);
	CheckSound(cell);
	return 0;
}
