#include "gmx/level/recipes.h"

#include "gmx/log.h"

#include <algorithm>
#include <array>
#include <iterator>
#include <thread>

namespace gmx::level
{
	bool Recipes::Load(Lumps lumps, const std::vector<std::string>& strings, const std::vector<gmxmap::Material>& materials, std::string& error)
	{
		const auto count = static_cast<std::uint32_t>(materials.size());
		std::vector<gmxrecipes::Recipe> recipes;
		if (!gmxrecipes::Read(lumps.recipes, lumps.text, lumps.lists, lumps.cells, strings, count, lumps.read, recipes, error))
			return false;
		recipes_.clear();
		materials_.clear();
		for (auto& recipe : recipes)
		{
			One& one = recipes_.emplace_back(std::make_unique<recipe::Builder>(std::move(recipe), count), std::make_unique<std::atomic<bool>>(false));
			std::ranges::copy_if(one.builder->Materials(), std::back_inserter(materials_), [&](std::uint32_t m) { return !(materials[m].flags & gmxmap::MaterialWater); });
		}
		std::ranges::sort(materials_);
		materials_.erase(std::ranges::unique(materials_).begin(), materials_.end());
		cells_ = std::move(lumps.cells);
		read_ = std::move(lumps.read);
		return true;
	}

	void Recipes::Whole(recipe::Liquids& out)
	{
		for (auto& one : recipes_)
		{
			one.bodyFirst = static_cast<std::uint32_t>(out.bodies.size());
			if (std::string error; !one.builder->Whole(out, error))
				Log::Warning("recipe {}: nothing made for the whole map: {}", one.builder->Name(), error);
			one.bodyCount = static_cast<std::uint32_t>(out.bodies.size()) - one.bodyFirst;
		}
	}

	void Recipes::Surfaces(liquid::Surfaces& out) const
	{
		std::vector<const gmxmap::RecipeCell*> cells;
		for (const auto& cell : cells_)
		{
			if (cell.level == 0 && recipes_[cell.recipe].bodyCount)
				cells.push_back(&cell);
		}
		std::vector<std::shared_ptr<const liquid::Surface>> made(cells.size());
		std::atomic<std::size_t> next{0};
		const auto work = [&] {
			for (std::size_t n; (n = next++) < cells.size();)
			{
				const auto& cell = *cells[n];
				const One& one = recipes_[cell.recipe];
				std::vector<std::uint8_t> block;
				std::string error = "its numbers can't be read";
				recipe::LiquidSurface near_, far;
				const auto own = [&](recipe::LiquidSurface& surface) {
					const auto body = [&](std::uint32_t& b) {
						b += one.bodyFirst;
						return b - one.bodyFirst < one.bodyCount;
					};
					return std::ranges::all_of(surface.triangles, [&](auto& t) { return body(t.body) && (t.other == recipe::NoLiquid || body(t.other)); }) &&
						std::ranges::all_of(surface.drops, [&](auto& d) { return body(d.body); });
				};
				if (!gmxrecipes::ReadBlock(read_, cell.data, cell.dataLength, cell.dataFull, block) || !one.builder->Surface(block, recipe::Detail::Near, near_, error) ||
					!one.builder->Surface(block, recipe::Detail::Far, far, error) || !(error = "it has a liquid that isn't there", own(near_) && own(far)))
				{
					if (!one.said->exchange(true))
						Log::Warning("recipe {}: no liquid at {} {}: {}", one.builder->Name(), cell.index[0], cell.index[1], error);
					continue;
				}
				if (near_.triangles.empty() && near_.drops.empty())
					continue;
				auto surface = std::make_shared<liquid::Surface>(
					std::array{cell.index[0] * gmxmap::SweepCellSize, cell.index[1] * gmxmap::SweepCellSize, cell.base}, std::move(near_));
				surface->far = std::move(far);
				made[n] = std::move(surface);
			}
		};
		std::vector<std::thread> pool;
		for (std::size_t t = 1; t < std::min<std::size_t>(std::thread::hardware_concurrency(), cells.size()); ++t)
			pool.emplace_back(work);
		work();
		for (auto& thread : pool)
			thread.join();
		for (std::size_t n = 0; n < cells.size(); ++n)
		{
			if (made[n])
				out.Add(cells[n]->index[0], cells[n]->index[1], std::move(made[n]));
		}
	}

	std::vector<std::tuple<std::uint32_t, std::int32_t, std::int32_t>> Recipes::FarSquares() const
	{
		std::vector<std::tuple<std::uint32_t, std::int32_t, std::int32_t>> squares;
		for (const auto& cell : cells_)
		{
			const std::tuple square(cell.level, cell.index[0], cell.index[1]);
			if (cell.level > 0 && (squares.empty() || squares.back() != square))
				squares.push_back(square);
		}
		return squares;
	}

	void Recipes::Add(std::uint32_t level, std::int32_t x, std::int32_t y, double base, std::uint32_t sweeps, recipe::Detail detail, gmxsweep::Cell& out,
		std::uint32_t farLevel, double finest) const
	{
		const auto before = [](const gmxmap::RecipeCell& cell, const std::tuple<std::uint32_t, std::int32_t, std::int32_t>& key) {
			return std::tuple(cell.level, cell.index[1], cell.index[0]) < key;
		};
		const std::tuple key(level, y, x);
		for (auto cell = std::lower_bound(cells_.begin(), cells_.end(), key, before); cell != cells_.end() && std::tuple(cell->level, cell->index[1], cell->index[0]) == key; ++cell)
		{
			const One& one = recipes_[cell->recipe];
			if (level == 0 && detail == recipe::Detail::Far && farLevel >= one.builder->FarLevels())
				continue;
			std::vector<std::uint8_t> block;
			std::string error = "its numbers can't be read";
			const std::size_t first = out.vertices.size();
			if (gmxrecipes::ReadBlock(read_, cell->data, cell->dataLength, cell->dataFull, block) && one.builder->Build(block, sweeps, detail, out, error, finest))
			{
				const auto up = static_cast<float>(cell->base - base);
				for (std::size_t v = first; up != 0.0f && v < out.vertices.size(); ++v)
					out.vertices[v].position[2] += up;
			}
			else if (!one.said->exchange(true))
				Log::Warning("recipe {}: nothing made at {} {}: {}", one.builder->Name(), x, y, error);
		}
	}

	std::size_t Recipes::Bytes() const
	{
		return cells_.capacity() * sizeof(gmxmap::RecipeCell);
	}
}
