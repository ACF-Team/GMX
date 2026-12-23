#pragma once

#include "recipe/budget.h"

#include "hammer/curvegeometry.h"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

// Curves with a cross-section, as recipes see them. They're called roads there, whatever they are

namespace gmx::recipe
{
	/// How far round a square of the map a recipe gets to see
	inline constexpr double Around = 16384.0;

	/// Part of the map. What a run makes outside it is left out: the run for the square that's in makes it as well
	struct Square
	{
		/// The same for a triangle's middle whichever square it's asked about
		bool Has(double x, double y) const { return x >= x0 && x < x1 && y >= y0 && y < y1; }

		double x0, y0, x1, y1;
	};

	struct Road
	{
		std::uint32_t curve = 0;
		std::uint32_t spline = 0;
		/// Where it goes, bend by bend. Two at least
		std::vector<curvegeometry::Row> rows;

		/// Its deck across, and how high that is over its line
		double deck0 = 0.0, deck1 = 0.0, deckY = 0.0;
		/// What's beside the deck on its left and right: how wide, 0 for nothing, and which section
		double wide[2] = {};
		std::uint32_t sideSection[2] = {};
		std::string sideMaterial;
		/// How high that stands over the deck, and how far down the cross-section goes
		double high = 0.0, down = 0.0;
		/// Its sections' materials, empty for the curve's own
		std::vector<std::string> materials;

		double From() const { return rows.front().flDistance; }
		double To() const { return rows.back().flDistance; }
		/// The furthest it and what's beside it reach from its line, where its radius is 1
		double Across() const { return std::max(std::abs(deck0) + wide[0], std::abs(deck1) + wide[1]); }
		/// The row a distance along it, between two or at an end
		curvegeometry::Row At(double distance) const;
		/// A point of that row: across, from its line, on the deck
		static DVector DeckPoint(const Road& road, const curvegeometry::Row& row, double across);
	};

	struct Along
	{
		double distance = 0.0, across = 0.0, height = 0.0;
	};

	/// Every road there is, with a grid of what's where. For a square only what's in or around it: one that leaves and comes
	/// back is two. Distances along them are the whole road's
	class Roads
	{
	public:
		/// World units a square of the grid is across
		static constexpr double Cell = 2048.0;

		Roads(const std::vector<curvegeometry::JoinCurve>& curves, const Budget& budget, const Square* only);

		std::size_t Count() const { return roads_.size(); }
		const Road& operator[](std::size_t i) const { return roads_[i]; }
		Road& operator[](std::size_t i) { return roads_[i]; }
		const curvegeometry::JoinCurve& CurveOf(const Road& road) const { return curves_[road.curve]; }

		/// fn(road, row) for each stretch between a row and the next that can be in a box. Some more than once
		template <class Fn>
		void ForEachNear(double x0, double y0, double x1, double y1, Fn&& fn) const;

		/// Where a place is along a road, looking between two distances
		static Along Nearest(const Road& road, double x, double y, double from, double to);

	private:
		static std::uint64_t KeyOf(std::int64_t x, std::int64_t y)
		{
			return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(x)) << 32) | static_cast<std::uint32_t>(y);
		}

		const std::vector<curvegeometry::JoinCurve>& curves_;
		std::vector<Road> roads_;
		/// By stretch: the road it's of. A road's are one after another
		std::vector<std::uint32_t> stretchRoad_;
		/// By road: its first stretch
		std::vector<std::uint32_t> firstStretch_;
		/// Squares and the stretches in them, in order
		std::vector<std::pair<std::uint64_t, std::uint32_t>> grid_;
	};

	template <class Fn>
	void Roads::ForEachNear(double x0, double y0, double x1, double y1, Fn&& fn) const
	{
		for (auto y = static_cast<std::int64_t>(std::floor(y0 / Cell)); y <= static_cast<std::int64_t>(std::floor(y1 / Cell)); ++y)
		{
			for (auto x = static_cast<std::int64_t>(std::floor(x0 / Cell)); x <= static_cast<std::int64_t>(std::floor(x1 / Cell)); ++x)
			{
				const auto key = KeyOf(x, y);
				for (auto it = std::lower_bound(grid_.begin(), grid_.end(), std::make_pair(key, 0u)); it != grid_.end() && it->first == key; ++it)
				{
					const auto road = stretchRoad_[it->second];
					const auto row = it->second - firstStretch_[road];
					const auto &one = roads_[road];
					const auto &a = one.rows[row].position, &b = one.rows[row + 1].position;
					const double wide = one.Across() *
						std::max(one.rows[row].flRadius, one.rows[row + 1].flRadius);
					if (std::max(a.x, b.x) + wide < x0 || std::min(a.x, b.x) - wide > x1 || std::max(a.y, b.y) + wide < y0 || std::min(a.y, b.y) - wide > y1)
						continue;
					fn(road, row);
				}
			}
		}
	}
}
