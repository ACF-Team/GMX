#pragma once

#include "gmx/level/level.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace gmx::level
{
	/// Finds a level's plants around a box. Squares of foliage with many plants have them sorted into smaller squares, the others
	/// are looked through. Each plant is in the one its origin is in
	class PlantIndex
	{
	public:
		/// reach: by FOLIAGE_MODELS, how far from its origin a plant gets, 0 to leave it out
		void Index(const Level& level, std::vector<float> reach);

		/// Each plant whose cube of its reach overlaps the box, once: fn(cell, plant, reach). level: the one that was indexed
		template <class Fn>
		void ForEachNear(const Level& level, const partition::Bounds& box, Fn&& fn) const
		{
			if (mostReach_ <= 0.0f)
				return;
			math::Vector3d around{mostReach_, mostReach_, mostReach_};
			level.ForEachFoliageCell(partition::Bounds{box.min - around, box.max + around}, [&](const gmxmap::FoliageCell& cell) {
				// the places in the cell that can reach the box
				auto within = [](double at) { return static_cast<std::int64_t>(std::clamp(at, -1.0, gmxmap::FoliageCellSize)); };
				const double x = cell.index[0] * gmxmap::FoliageCellSize, y = cell.index[1] * gmxmap::FoliageCellSize;
				const auto x0 = within(box.min.x - mostReach_ - x), x1 = within(box.max.x + mostReach_ - x);
				const auto y0 = within(box.min.y - mostReach_ - y), y1 = within(box.max.y + mostReach_ - y);
				auto look = [&](const gmxmap::Foliage& plant) {
					const auto px = static_cast<std::int64_t>(plant.x), py = static_cast<std::int64_t>(plant.y);
					if (px < x0 || px > x1 || py < y0 || py > y1)
						return;
					const double reach = reach_[plant.model];
					if (reach <= 0.0)
						return;
					double origin[3];
					gmxmap::FoliageOrigin(cell, plant, origin);
					for (std::size_t axis = 0; axis < 3; ++axis)
					{
						if (origin[axis] - reach > box.max[axis] || origin[axis] + reach < box.min[axis])
							return;
					}
					fn(cell, plant, reach_[plant.model]);
				};
				const auto grid = grids_[static_cast<std::size_t>(&cell - level.foliageCells.data())];
				if (grid == gmxmap::NoIndex)
				{
					for (auto i = cell.first; i < cell.first + cell.count; ++i)
						look(level.foliage[i]);
					return;
				}
				const auto left = std::max<std::int64_t>(x0, 0) / SquareSize, right = std::min<std::int64_t>(x1, gmxmap::FoliagePlaces - 1) / SquareSize;
				const auto top = std::min<std::int64_t>(y1, gmxmap::FoliagePlaces - 1) / SquareSize;
				if (x1 < 0 || y1 < 0 || left > right)
					return;
				for (auto row = std::max<std::int64_t>(y0, 0) / SquareSize; row <= top; ++row)
				{
					const auto* starts = starts_.data() + grid + row * Side;
					for (auto i = starts[left]; i < starts[right + 1]; ++i)
						look(level.foliage[plants_[i]]);
				}
			});
		}

		std::size_t Bytes() const { return (reach_.capacity() + grids_.capacity() + starts_.capacity() + plants_.capacity()) * 4; }

		static constexpr std::uint32_t SquareSize = 1024;
		static constexpr std::uint32_t Side = gmxmap::FoliagePlaces / SquareSize;
		/// A square of foliage with fewer isn't sorted
		static constexpr std::uint32_t Crowded = 256;

	private:
		std::vector<float> reach_;
		float mostReach_ = 0.0f;
		/// By FOLIAGE_CELLS, where its squares are in starts_, NoIndex for one that isn't sorted
		std::vector<std::uint32_t> grids_;
		/// Where each square's plants start in plants_, a row of x at a time, and where the last one's end
		std::vector<std::uint32_t> starts_;
		/// FOLIAGE
		std::vector<std::uint32_t> plants_;
	};
}
