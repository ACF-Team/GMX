#include "recipe_cells.h"
#include "recipe_input.h"

#include "recipe/build.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

// What the game makes of a map's squares: buildings nobody would draw, lists of any numbers their columns can have, and
// blocks that aren't what was packed. Whatever comes in, what comes out is sound, and the same without LuaJIT's compiler

namespace recipe = gmx::recipe;

namespace
{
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

	recipe::Builder& BuilderOf(std::size_t which, bool compiled)
	{
		static std::vector<std::unique_ptr<recipe::Builder>>* const builders = [] {
			auto* made = new std::vector<std::unique_ptr<recipe::Builder>>;
			for (const auto& recipe : Recipes())
			{
				for (const bool compile : {false, true})
				{
					made->push_back(std::make_unique<recipe::Builder>(recipe, Materials));
					made->back()->limits.compile = compile;
					made->back()->limits.seconds = 20.0;
				}
			}
			return made;
		}();
		return *(*builders)[which * 2 + compiled];
	}

	/// Rows of what each column can have
	std::vector<gmxlists::Rows> AnyRows(Choices& choices, const gmxrecipes::Recipe& recipe)
	{
		std::vector<gmxlists::Rows> rows(recipe.lists.size());
		for (auto& list : rows)
			list.count = static_cast<std::uint32_t>(choices.OneIn(8) ? 0 : 1 + choices.Below(choices.OneIn(6) ? 300 : 24));
		for (std::size_t l = 0; l < rows.size(); ++l)
		{
			for (std::uint32_t i = 0; i < rows[l].count; ++i)
			{
				for (const auto& column : recipe.lists[l].columns)
				{
					double value = 0.0;
					if (column.kind == gmxlists::Kind::Row)
						value = choices.Below(static_cast<int>(rows[column.of].count));
					else if (column.kind == gmxlists::Kind::SharedRow)
						value = choices.Below(static_cast<int>(recipe.sharedRows[column.of].count));
					else if (column.kind == gmxlists::Kind::Float)
						value = choices.OneIn(12) ? choices.Wild() : choices.Between(-8.0, 8.0);
					else
						value = choices.OneIn(20) ? choices.Wild() : choices.OneIn(2) ? choices.Below(5) : std::floor(choices.Between(-900.0, 900.0));
					rows[l].values.push_back(std::isfinite(value) && std::abs(value) < 1e14 ? value : 0.0);
				}
			}
		}
		return rows;
	}
}

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size)
{
	Choices choices(data, size);
	std::size_t which = 0;
	std::vector<std::uint8_t> block;
	const int way = choices.Below(6);
	if (way == 0 && size > 1)
	{
		which = data[size - 1] % 3;
		block.assign(data + 1, data + size);
	}
	else if (way > 3)
	{
		which = static_cast<std::size_t>(choices.Below(3));
		block = gmxlists::Pack(Recipes()[which].lists, AnyRows(choices, Recipes()[which]));
	}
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
		block = gmxlists::Pack(Recipes()[0].lists, rows);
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
			made[i] = BuilderOf(which, i != 0).Build(block, 3, detail, cells[i], errors[i]);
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
