#pragma once

#include "gmxrecipes.h"
#include "gmxsweep.h"

#include "gmx/liquid/join.h"
#include "recipe/build.h"

#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <tuple>
#include <vector>

// What a GMX map has recipes make: buildings and the like, a square's lists handed to the recipe's Lua as the square is
// needed. Nothing here knows what they are

namespace gmx::level
{
	class Recipes
	{
	public:
		struct Lumps
		{
			std::vector<gmxmap::Recipe> recipes;
			std::vector<std::uint8_t> text, lists;
			std::vector<gmxmap::RecipeCell> cells;
			gmxrecipes::ReadData read;
		};

		/// False with why when they don't fit each other or the map
		bool Load(Lumps lumps, const std::vector<std::string>& strings, const std::vector<gmxmap::Material>& materials, std::string& error);

		/// What there is over level 0: a square's level and index
		std::vector<std::tuple<std::uint32_t, std::int32_t, std::int32_t>> FarSquares() const;

		/// What they make of a square, added to out from its corner at base. sweeps: how many it has. farLevel: the
		/// level of what's drawn far off it's for, some recipes have nothing in the coarser ones. One that goes wrong is left
		/// out and says so once. finest: Builder::Build's. Any thread
		void Add(std::uint32_t level, std::int32_t x, std::int32_t y, double base, std::uint32_t sweeps, recipe::Detail detail, gmxsweep::Cell& out, std::uint32_t farLevel = 0,
			double finest = 0.0) const;

		/// What they have for the whole map, added to out. One that goes wrong is left out and says so
		void Whole(recipe::Liquids& out);
		struct Square
		{
			std::int32_t x, y;
			liquid::Part surface;
		};
		/// The liquids of all their squares, once Whole has been. On every core
		std::vector<Square> Surfaces() const;

		/// The materials they can draw with. Not liquids', whose surfaces aren't triangles of theirs
		const std::vector<std::uint32_t>& Materials() const { return materials_; }

		std::size_t Bytes() const;

	private:
		struct One
		{
			std::unique_ptr<recipe::Builder> builder;
			std::unique_ptr<std::atomic<bool>> said;
			/// Its own among all the liquids
			std::uint32_t bodyFirst = 0, bodyCount = 0;
		};

		std::vector<One> recipes_;
		std::vector<gmxmap::RecipeCell> cells_;
		std::vector<std::uint32_t> materials_;
		gmxrecipes::ReadData read_;
	};
}
