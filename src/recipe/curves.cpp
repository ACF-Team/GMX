#include "recipe/curves.h"

#include "recipe/parallel.h"

#include <algorithm>
#include <cfloat>
#include <cmath>

namespace gmx::recipe
{
	using curvegeometry::ProfilePoint;
	using curvegeometry::Row;
	using curvegeometry::Section;

	namespace
	{
		constexpr double MostPosition = 5e8, MostStretch = 1.7e7, MostWidth = 65536.0;

		/// Whether a recipe can work with it: no broken numbers, nothing endless
		bool IsSane(const Road& road)
		{
			if (road.rows.size() < 2 || !(road.To() - road.From() > 1e-3) || !(road.deck1 - road.deck0 > 0.0) || !(road.deck1 - road.deck0 < MostWidth) ||
				!(road.wide[0] < MostWidth) || !(road.wide[1] < MostWidth))
				return false;
			for (std::size_t i = 0; i < road.rows.size(); ++i)
			{
				const Row& row = road.rows[i];
				for (const DVector* v : {&row.position, &row.right, &row.up, &row.tangent})
				{
					if (!(std::abs(v->x) < MostPosition) || !(std::abs(v->y) < MostPosition) || !(std::abs(v->z) < MostPosition))
						return false;
				}
				if (!(std::abs(row.flRadius) < MostPosition) || !(std::abs(row.flDistance) < MostPosition))
					return false;
				if (i && (!((row.position - road.rows[i - 1].position).Length() < MostStretch) || row.flDistance < road.rows[i - 1].flDistance))
					return false;
			}
			return true;
		}
	}

	Row Road::At(double distance) const
	{
		return curvegeometry::detail::RowAt(rows, distance == distance ? distance : From());
	}

	DVector Road::DeckPoint(const Road& road, const Row& row, double across)
	{
		return row.position + (row.right * across + row.up * road.deckY) * row.flRadius;
	}

	Roads::Roads(const std::vector<curvegeometry::JoinCurve>& curves, const Budget& budget, const Square* only) : curves_(curves)
	{
		std::vector<std::vector<Road>> parts(curves.size());
		ForEach(budget, curves.size(), 64, [&](std::size_t c) {
			const auto& settings = *curves[c].pSettings;
			Road road;
			road.curve = static_cast<std::uint32_t>(c);
			if (!curvegeometry::DeckExtent(settings, curves[c].pBevel, road.deck0, road.deck1, road.deckY))
				return;
			const std::vector<Section> sections = curvegeometry::detail::MakeSections(settings, curves[c].pBevel);
			for (std::uint32_t n = 0; n < sections.size(); ++n)
			{
				const Section& section = sections[n];
				road.materials.push_back(section.material);
				double low = DBL_MAX, high = -DBL_MAX, top = 0.0;
				for (const ProfilePoint& p : section.points)
				{
					low = std::min(low, p.x + settings.flOffset);
					high = std::max(high, p.x + settings.flOffset);
					top = std::max(top, p.y - road.deckY);
					road.down = std::min(road.down, p.y - road.deckY);
				}
				if (!section.bClosed || section.material.empty() || (low < road.deck1 - 1.0 && high > road.deck0 + 1.0))
					continue;
				const bool right = high > road.deck1 + 1.0;
				road.wide[right] = high - low;
				road.sideSection[right] = n;
				road.sideMaterial = section.material;
				road.high = std::max(road.high, top);
			}
			for (std::uint32_t s = 0; s < curves[c].pData->splines.size(); ++s)
			{
				if (curveops::IsCyclic(curves[c].pData->splines[s]))
					continue;
				const auto samples = curveops::Evaluate(*curves[c].pData, s);
				if (samples.size() < 2)
					continue;
				road.spline = s;
				road.rows.clear();
				curvegeometry::detail::MakeFrames(road.rows, samples, settings, false);
				if (!IsSane(road))
					continue;
				if (!only)
				{
					parts[c].push_back(road);
					continue;
				}
				const auto isNear = [&](const Row& a, const Row& b) {
					return std::max(a.position.x, b.position.x) >= only->x0 - Around && std::min(a.position.x, b.position.x) <= only->x1 + Around &&
						std::max(a.position.y, b.position.y) >= only->y0 - Around && std::min(a.position.y, b.position.y) <= only->y1 + Around;
				};
				const std::vector<Row> rows = std::move(road.rows);
				for (std::size_t i = 0; i + 1 < rows.size();)
				{
					std::size_t last = i;
					while (last + 1 < rows.size() && isNear(rows[last], rows[last + 1]))
						++last;
					if (last > i)
					{
						road.rows.assign(rows.begin() + static_cast<std::ptrdiff_t>(i), rows.begin() + static_cast<std::ptrdiff_t>(last) + 1);
						if (road.To() - road.From() > 1e-3)
							parts[c].push_back(road);
					}
					i = std::max(last, i + 1);
				}
			}
		});
		for (auto& part : parts)
		{
			for (auto& road : part)
				roads_.push_back(std::move(road));
		}

		for (std::uint32_t r = 0; r < roads_.size(); ++r)
		{
			firstStretch_.push_back(static_cast<std::uint32_t>(stretchRoad_.size()));
			stretchRoad_.insert(stretchRoad_.end(), roads_[r].rows.size() - 1, r);
		}
		std::vector<std::vector<std::pair<std::uint64_t, std::uint32_t>>> cells(roads_.size());
		ForEach(budget, roads_.size(), 64, [&](std::size_t r) {
			const Road& road = roads_[r];
			const double across = std::max(std::abs(road.deck0 - road.wide[0]), std::abs(road.deck1 + road.wide[1]));
			for (std::uint32_t i = 0; i + 1 < road.rows.size(); ++i)
			{
				const Row &a = road.rows[i], &b = road.rows[i + 1];
				const double wide = across * std::max(a.flRadius, b.flRadius);
				const DVector way = b.position - a.position;
				// a square's length at a time, a long slanted one's box is mostly empty
				const int pieces = std::max(1, static_cast<int>(std::ceil(std::max(std::abs(way.x), std::abs(way.y)) / Cell)));
				for (int k = 0; k < pieces; ++k)
				{
					const DVector p = a.position + way * (static_cast<double>(k) / pieces), q = a.position + way * ((k + 1.0) / pieces);
					auto cell = [](double v) { return static_cast<std::int64_t>(std::floor(v / Cell)); };
					for (auto y = cell(std::min(p.y, q.y) - wide); y <= cell(std::max(p.y, q.y) + wide); ++y)
					{
						for (auto x = cell(std::min(p.x, q.x) - wide); x <= cell(std::max(p.x, q.x) + wide); ++x)
							cells[r].push_back({KeyOf(x, y), firstStretch_[r] + i});
					}
				}
			}
		});
		for (auto& part : cells)
		{
			grid_.insert(grid_.end(), part.begin(), part.end());
			std::vector<std::pair<std::uint64_t, std::uint32_t>>().swap(part);
		}
		ParallelSort(budget, grid_, [](const auto& a, const auto& b) { return a < b; });
		grid_.erase(std::unique(grid_.begin(), grid_.end()), grid_.end());
	}

	Along Roads::Nearest(const Road& road, double x, double y, double from, double to)
	{
		Along found{from == from ? from : road.From(), 0.0, 0.0};
		double best = DBL_MAX;
		const auto first = std::lower_bound(road.rows.begin(), road.rows.end(), from - 1.0, [](const Row& row, double d) { return row.flDistance < d; });
		for (auto j = std::max<std::ptrdiff_t>(1, first - road.rows.begin()); j < static_cast<std::ptrdiff_t>(road.rows.size()); ++j)
		{
			const Row &a = road.rows[static_cast<std::size_t>(j - 1)], &b = road.rows[static_cast<std::size_t>(j)];
			if (a.flDistance > to + 1.0)
				break;
			const double dx = b.position.x - a.position.x, dy = b.position.y - a.position.y, length2 = dx * dx + dy * dy;
			if (length2 < 1e-9)
				continue;
			const double t = std::clamp(((x - a.position.x) * dx + (y - a.position.y) * dy) / length2, 0.0, 1.0);
			const double ex = x - a.position.x - dx * t, ey = y - a.position.y - dy * t, away = ex * ex + ey * ey;
			if (!(away < best - 1e-9))
				continue;
			best = away;
			const double side = (a.right.x + b.right.x) * ex + (a.right.y + b.right.y) * ey;
			found.distance = a.flDistance + (b.flDistance - a.flDistance) * t;
			found.across = side < 0.0 ? -std::sqrt(away) : std::sqrt(away);
			found.height = a.position.z + (b.position.z - a.position.z) * t + road.deckY;
		}
		return found;
	}
}
