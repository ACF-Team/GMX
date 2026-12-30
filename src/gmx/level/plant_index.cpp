#include "gmx/level/plant_index.h"

#include <array>

namespace gmx::level
{
	void PlantIndex::Index(const Level& level, std::vector<float> reach)
	{
		reach_ = std::move(reach);
		mostReach_ = reach_.empty() ? 0.0f : std::ranges::max(reach_);
		grids_.assign(level.foliageCells.size(), gmxmap::NoIndex);
		starts_.clear();
		plants_.clear();
		if (mostReach_ <= 0.0f)
			return;
		for (std::size_t c = 0; c < level.foliageCells.size(); ++c)
		{
			const auto& cell = level.foliageCells[c];
			if (cell.count < Crowded)
				continue;
			auto squareOf = [](const gmxmap::Foliage& plant) {
				return static_cast<std::size_t>(plant.y / SquareSize * Side + plant.x / SquareSize);
			};
			std::array<std::uint32_t, Side * Side + 1> starts{};
			for (auto i = cell.first; i < cell.first + cell.count; ++i)
			{
				const auto& plant = level.foliage[i];
				if (reach_[plant.model] > 0.0f)
					++starts[squareOf(plant) + 1];
			}
			starts[0] = static_cast<std::uint32_t>(plants_.size());
			for (std::size_t s = 1; s < starts.size(); ++s)
				starts[s] += starts[s - 1];
			plants_.resize(starts.back());
			auto next = starts;
			for (auto i = cell.first; i < cell.first + cell.count; ++i)
			{
				const auto& plant = level.foliage[i];
				if (reach_[plant.model] > 0.0f)
					plants_[next[squareOf(plant)]++] = i;
			}
			grids_[c] = static_cast<std::uint32_t>(starts_.size());
			starts_.insert(starts_.end(), starts.begin(), starts.end());
		}
		starts_.shrink_to_fit();
		plants_.shrink_to_fit();
	}
}
