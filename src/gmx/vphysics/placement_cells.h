#pragma once

#include <algorithm>
#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>

// Which placements reach into which square cells. Each is kept in cells about its own size, four at most: ground far out
// is thousands of a player's cells wide

namespace gmx
{
	struct CellKey
	{
		std::int32_t x = 0;
		std::int32_t y = 0;
		auto operator<=>(const CellKey&) const = default;
	};

	struct CellHash
	{
		std::size_t operator()(const CellKey& key) const
		{
			auto mix = (static_cast<std::uint64_t>(static_cast<std::uint32_t>(key.x)) << 32 | static_cast<std::uint32_t>(key.y)) *
				0x9E3779B97F4A7C15ull;
			return static_cast<std::size_t>(mix ^ (mix >> 29));
		}
	};

	/// The cells from low's to high's
	struct CellRange
	{
		CellKey low;
		CellKey high;

		bool Contains(const CellKey& key) const { return key.x >= low.x && key.x <= high.x && key.y >= low.y && key.y <= high.y; }

		double Count() const { return (static_cast<double>(high.x) - low.x + 1.0) * (static_cast<double>(high.y) - low.y + 1.0); }

		/// fn( key ) for each of a set's or map's cells in it, until fn returns true. Whether one did
		template <class Cells, class Fn>
		bool AnyOf(const Cells& cells, Fn&& fn) const
		{
			auto keyOf = [](const auto& entry) -> const CellKey& {
				if constexpr (requires { entry.first; })
					return entry.first;
				else
					return entry;
			};
			if (Count() > static_cast<double>(cells.size()))
			{
				for (const auto& entry : cells)
				{
					if (Contains(keyOf(entry)) && fn(entry))
						return true;
				}
				return false;
			}
			for (auto y = low.y; y <= high.y; ++y)
			{
				for (auto x = low.x; x <= high.x; ++x)
				{
					auto found = cells.find(CellKey{x, y});
					if (found != cells.end() && fn(*found))
						return true;
				}
			}
			return false;
		}
	};

	class PlacementCells
	{
	public:
		void Add(std::uint32_t index, const CellRange& range)
		{
			auto wide = std::max(static_cast<std::int64_t>(range.high.x) - range.low.x, static_cast<std::int64_t>(range.high.y) - range.low.y);
			std::size_t level = 0;
			while (level + 1 < levels_.size() && (wide >> level) > 1)
				++level;
			for (auto y = range.low.y >> level; y <= range.high.y >> level; ++y)
			{
				for (auto x = range.low.x >> level; x <= range.high.x >> level; ++x)
					levels_[level][CellKey{x, y}].push_back({index, range});
			}
		}

		/// fn( index ) for each placement that reaches into a cell, until fn returns true. Whether one did
		template <class Fn>
		bool AnyAt(const CellKey& key, Fn&& fn) const
		{
			for (std::size_t level = 0; level < levels_.size(); ++level)
			{
				if (levels_[level].empty())
					continue;
				auto found = levels_[level].find(CellKey{key.x >> level, key.y >> level});
				if (found == levels_[level].end())
					continue;
				for (const auto& entry : found->second)
				{
					if (entry.range.Contains(key) && fn(entry.index))
						return true;
				}
			}
			return false;
		}

		void Clear()
		{
			for (auto& level : levels_)
				level = {};
		}

		std::size_t CellCount() const
		{
			std::size_t count = 0;
			for (const auto& level : levels_)
				count += level.size();
			return count;
		}

	private:
		struct Entry
		{
			std::uint32_t index;
			CellRange range;
		};

		std::array<std::unordered_map<CellKey, std::vector<Entry>, CellHash>, 31> levels_;
	};
}
