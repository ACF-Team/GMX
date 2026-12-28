#pragma once

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace gmx::level
{
	/// Finds cells by x and y in a list sorted by key: x in its high half, y in its low one, both as unsigned.
	/// A bit for every square between the outermost cells, and how many cells come before every 64 of them. Cells too far apart
	/// for that are searched for
	class CellGrid
	{
	public:
		/// The cells stay as they are from here on
		template <class Cell>
		void Index(const std::vector<Cell>& cells)
		{
			blocks_.clear();
			x_ = y_ = {};
			for (const auto& cell : cells)
			{
				x_.Include(static_cast<std::int32_t>(cell.key >> 32));
				y_.Include(static_cast<std::int32_t>(cell.key & 0xFFFFFFFFu));
			}
			const double squares = static_cast<double>(x_.Size()) * static_cast<double>(y_.Size());
			if (cells.empty() || squares > std::max(static_cast<double>(cells.size()) * MostPerCell, 1048576.0))
				return;
			blocks_.resize(static_cast<std::size_t>(x_.Size() * y_.Size() / 64 + 1));
			for (const auto& cell : cells)
			{
				const auto square = SquareOf(static_cast<std::int32_t>(cell.key >> 32), static_cast<std::int32_t>(cell.key & 0xFFFFFFFFu));
				blocks_[square / 64].filled |= std::uint64_t{1} << (square % 64);
			}
			std::uint32_t before = 0;
			for (auto& block : blocks_)
			{
				block.before = before;
				before += static_cast<std::uint32_t>(std::popcount(block.filled));
			}
		}

		/// Null when there's none. cells: the ones that were indexed
		template <class Cell>
		const Cell* Find(const std::vector<Cell>& cells, std::int64_t x, std::int64_t y) const
		{
			if (!x_.Has(x) || !y_.Has(y))
				return nullptr;
			if (blocks_.empty())
			{
				const auto key = (static_cast<std::uint64_t>(static_cast<std::uint32_t>(x)) << 32) | static_cast<std::uint32_t>(y);
				auto cell = std::lower_bound(cells.begin(), cells.end(), key, [](const Cell& each, std::uint64_t k) { return each.key < k; });
				return cell != cells.end() && cell->key == key ? &*cell : nullptr;
			}
			const auto square = SquareOf(x, y);
			const auto& block = blocks_[square / 64];
			const auto bit = std::uint64_t{1} << (square % 64);
			return block.filled & bit ? &cells[block.before + static_cast<std::size_t>(std::popcount(block.filled & (bit - 1)))] : nullptr;
		}

		std::size_t Bytes() const { return blocks_.capacity() * sizeof(Block); }

	private:
		static constexpr double MostPerCell = 64.0;

		struct Block
		{
			std::uint64_t filled = 0;
			std::uint64_t before = 0;
		};

		/// From the lowest to the highest on one axis, in the order they have as unsigned: 0 and up, then the negative ones
		struct Range
		{
			std::int64_t low = 0;
			std::int64_t high = -1;

			void Include(std::int64_t at)
			{
				const bool first = high < low;
				low = first ? at : std::min(low, at);
				high = first ? at : std::max(high, at);
			}
			std::int64_t Size() const { return high - low + 1; }
			bool Has(std::int64_t at) const { return at >= low && at <= high; }
			std::int64_t PlaceOf(std::int64_t at) const
			{
				if (low >= 0 || high < 0)
					return at - low;
				return at >= 0 ? at : high + 1 + at - low;
			}
		};

		std::size_t SquareOf(std::int64_t x, std::int64_t y) const { return static_cast<std::size_t>(x_.PlaceOf(x) * y_.Size() + y_.PlaceOf(y)); }

		Range x_, y_;
		std::vector<Block> blocks_;
	};
}
