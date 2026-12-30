#include "gmx/liquid/area.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace gmx::liquid
{
	Area::Area(const gmxmap::Sea& sea, const std::vector<Ring>& rings) : gmxmap::Sea(sea)
	{
		constexpr double Far = std::numeric_limits<double>::infinity();
		areaMin[0] = areaMin[1] = Far;
		areaMax[0] = areaMax[1] = -Far;
		for (const auto& ring : rings)
		{
			for (std::size_t i = 0; i < ring.size(); ++i)
			{
				const auto &a = ring[i], &b = ring[(i + 1) % ring.size()];
				for (int axis = 0; axis < 2; ++axis)
				{
					areaMin[axis] = std::min(areaMin[axis], a[axis]);
					areaMax[axis] = std::max(areaMax[axis], a[axis]);
				}
				if (a[1] < b[1])
					edges_.push_back({a[0], a[1], b[0], b[1]});
				else if (b[1] < a[1])
					edges_.push_back({b[0], b[1], a[0], a[1]});
			}
		}
		if (edges_.empty())
		{
			// nothing is in it, and it isn't all of a rectangle
			areaMin[0] = areaMin[1] = Far;
			areaMax[0] = areaMax[1] = -Far;
			edges_.push_back({0.0, -Far, 0.0, -Far});
			bandFirst_ = {0, 0};
			return;
		}
		SortIntoBands();
		SplitCrossing();
	}

	void Area::SortIntoBands()
	{
		const std::size_t bands = std::clamp<std::size_t>(edges_.size() / 4, 1, 4096);
		bandFirst_.assign(bands + 1, 0);
		for (const auto& edge : edges_)
		{
			for (std::size_t b = BandOf(edge.y0), last = BandOf(edge.y1); b <= last; ++b)
				++bandFirst_[b + 1];
		}
		for (std::size_t b = 0; b < bands; ++b)
			bandFirst_[b + 1] += bandFirst_[b];
		banded_.resize(bandFirst_.back());
		auto next = bandFirst_;
		for (std::uint32_t e = 0; e < edges_.size(); ++e)
		{
			for (std::size_t b = BandOf(edges_[e].y0), last = BandOf(edges_[e].y1); b <= last; ++b)
				banded_[next[b]++] = e;
		}
	}

	void Area::SplitCrossing()
	{
		// an outline that's a tangle all over stays one
		constexpr std::size_t MostPairs = 50000000;
		std::size_t pairs = 0;
		std::vector<std::pair<std::uint32_t, double>> cuts;
		for (std::size_t band = 0; band + 1 < bandFirst_.size(); ++band)
		{
			const auto first = bandFirst_[band], last = bandFirst_[band + 1];
			pairs += std::size_t{last - first} * (last - first) / 2;
			if (pairs > MostPairs)
				return;
			for (auto i = first; i < last; ++i)
			{
				for (auto j = i + 1; j < last; ++j)
				{
					const auto &a = edges_[banded_[i]], &b = edges_[banded_[j]];
					const double low = std::max(a.y0, b.y0), high = std::min(a.y1, b.y1);
					if (!(high > low))
						continue;
					const double under = a.At(low) - b.At(low), over = a.At(high) - b.At(high);
					if (!((under < 0.0 && over > 0.0) || (under > 0.0 && over < 0.0)))
						continue;
					// pairs that share more than one band are found in each
					const double y = low + (high - low) * (under / (under - over));
					if (BandOf(y) != band)
						continue;
					cuts.emplace_back(banded_[i], y);
					cuts.emplace_back(banded_[j], y);
				}
			}
		}
		if (cuts.empty())
			return;
		std::ranges::sort(cuts);
		// the highest first, what's left under it is cut further
		for (std::size_t c = cuts.size(); c-- > 0;)
		{
			auto& edge = edges_[cuts[c].first];
			const double y = cuts[c].second;
			if (!(y > edge.y0 && y < edge.y1))
				continue;
			const Edge upper{edge.At(y), y, edge.x1, edge.y1};
			edge.x1 = upper.x0;
			edge.y1 = y;
			edges_.push_back(upper);
		}
		SortIntoBands();
	}

	std::size_t Area::BandOf(double y) const
	{
		const auto bands = static_cast<double>(bandFirst_.size() - 1);
		const double band = (y - areaMin[1]) / (areaMax[1] - areaMin[1]) * bands;
		return static_cast<std::size_t>(std::clamp(band, 0.0, bands - 1.0));
	}

	bool Area::Inside(double x, double y) const
	{
		if (!(x >= areaMin[0] && x <= areaMax[0] && y >= areaMin[1] && y <= areaMax[1]))
			return false;
		if (Whole())
			return true;
		const auto band = BandOf(y);
		bool inside = false;
		for (auto i = bandFirst_[band]; i < bandFirst_[band + 1]; ++i)
		{
			const auto& edge = edges_[banded_[i]];
			if (y >= edge.y0 && y < edge.y1 && x < edge.At(y))
				inside = !inside;
		}
		return inside;
	}

	std::vector<std::uint32_t> Area::Between(double y0, double y1) const
	{
		std::vector<std::uint32_t> found;
		if (!(y0 < areaMax[1] && y1 > areaMin[1]) || banded_.empty())
			return found;
		const auto first = BandOf(y0), last = BandOf(y1);
		for (auto i = bandFirst_[first]; i < bandFirst_[last + 1]; ++i)
		{
			if (const auto& edge = edges_[banded_[i]]; edge.y1 > y0 && edge.y0 < y1)
				found.push_back(banded_[i]);
		}
		std::ranges::sort(found);
		found.erase(std::ranges::unique(found).begin(), found.end());
		return found;
	}

	Area::Cover Area::Over(double x0, double y0, double x1, double y1) const
	{
		if (!(x0 < areaMax[0] && x1 > areaMin[0] && y0 < areaMax[1] && y1 > areaMin[1]))
			return Cover::None;
		if (Whole())
			return x0 >= areaMin[0] && y0 >= areaMin[1] && x1 <= areaMax[0] && y1 <= areaMax[1] ? Cover::All : Cover::Some;
		for (auto e : Between(y0, y1))
		{
			// the part of it at the box's heights
			const auto& edge = edges_[e];
			const double a = edge.At(std::max(y0, edge.y0)), b = edge.At(std::min(y1, edge.y1));
			if (std::max(a, b) > x0 && std::min(a, b) < x1)
				return Cover::Some;
		}
		return Inside((x0 + x1) * 0.5, (y0 + y1) * 0.5) ? Cover::All : Cover::None;
	}

	std::vector<Piece> Area::In(double x0, double y0, double x1, double y1) const
	{
		x0 = std::max(x0, areaMin[0]);
		y0 = std::max(y0, areaMin[1]);
		x1 = std::min(x1, areaMax[0]);
		y1 = std::min(y1, areaMax[1]);
		if (!(x1 > x0 && y1 > y0))
			return {};
		const auto cover = Over(x0, y0, x1, y1);
		if (cover == Cover::None)
			return {};
		if (cover == Cover::All)
			return {{{{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}}}};

		// slices in which no edge starts, ends or leaves the box
		auto near = Between(y0, y1);
		std::vector<double> cuts{y0, y1};
		auto cut = [&](double y) {
			if (y > y0 && y < y1)
				cuts.push_back(y);
		};
		for (auto e : near)
		{
			const auto& a = edges_[e];
			cut(a.y0);
			cut(a.y1);
			for (double x : {x0, x1})
			{
				if ((a.x0 < x) != (a.x1 < x))
					cut(a.y0 + (a.y1 - a.y0) * ((x - a.x0) / (a.x1 - a.x0)));
			}
		}
		std::ranges::sort(near, {}, [&](std::uint32_t e) { return edges_[e].y0; });
		std::ranges::sort(cuts);
		cuts.erase(std::ranges::unique(cuts).begin(), cuts.end());

		std::vector<Piece> pieces;
		// between which edges a piece is, and the pieces that end where the slice starts
		struct Open
		{
			std::uint32_t left, right;
			std::size_t piece;
		};
		std::vector<Open> open, next;
		std::vector<std::pair<double, std::uint32_t>> across;
		constexpr auto Side = std::numeric_limits<std::uint32_t>::max();
		// those that reach through the slice
		std::vector<std::uint32_t> through;
		std::size_t started = 0;
		for (std::size_t s = 0; s + 1 < cuts.size(); ++s)
		{
			const double low = cuts[s], high = cuts[s + 1], middle = low + (high - low) * 0.5;
			for (; started < near.size() && edges_[near[started]].y0 <= middle; ++started)
				through.push_back(near[started]);
			std::erase_if(through, [&](std::uint32_t e) { return edges_[e].y1 <= middle; });
			across.clear();
			for (auto e : through)
				across.emplace_back(edges_[e].At(middle), e);
			std::ranges::sort(across);
			next.clear();
			for (std::size_t i = 0; i + 1 < across.size(); i += 2)
			{
				const auto left = across[i].first <= x0 ? Side : across[i].second, right = across[i + 1].first >= x1 ? Side : across[i + 1].second;
				if (across[i + 1].first <= x0 || across[i].first >= x1)
					continue;
				const auto leftAt = [&](double y) { return left == Side ? x0 : std::clamp(edges_[left].At(y), x0, x1); };
				const auto rightAt = [&](double y) { return right == Side ? x1 : std::clamp(edges_[right].At(y), x0, x1); };
				const auto same = std::ranges::find_if(open, [&](const Open& o) { return o.left == left && o.right == right; });
				if (same != open.end())
				{
					auto& piece = pieces[same->piece];
					piece[2] = {rightAt(high), high};
					piece[3] = {leftAt(high), high};
					next.push_back(*same);
					continue;
				}
				next.push_back({left, right, pieces.size()});
				pieces.push_back({{{leftAt(low), low}, {rightAt(low), low}, {rightAt(high), high}, {leftAt(high), high}}});
			}
			std::swap(open, next);
		}
		return pieces;
	}

	namespace
	{
		std::uint64_t SquareKey(double x, double y)
		{
			return static_cast<std::uint64_t>(static_cast<std::uint32_t>(static_cast<std::int64_t>(x))) << 32 | static_cast<std::uint32_t>(static_cast<std::int64_t>(y));
		}
	}

	void AreaCells::Make(const std::vector<Area>& areas)
	{
		constexpr double Most = 64.0;
		all_.clear();
		wide_.clear();
		squares_.clear();
		for (const auto& area : areas)
		{
			const auto index = static_cast<std::uint32_t>(all_.size());
			all_.push_back({area.areaMin[0], area.areaMin[1], area.areaMax[0], area.areaMax[1]});
			const double x0 = std::floor(area.areaMin[0] / Size), y0 = std::floor(area.areaMin[1] / Size), x1 = std::floor(area.areaMax[0] / Size), y1 = std::floor(area.areaMax[1] / Size);
			if (!((x1 - x0 + 1.0) * (y1 - y0 + 1.0) <= Most))
			{
				wide_.push_back(index);
				continue;
			}
			for (double y = y0; y <= y1; ++y)
			{
				for (double x = x0; x <= x1; ++x)
					squares_[SquareKey(x, y)].push_back(index);
			}
		}
	}

	void AreaCells::Find(double x0, double y0, double x1, double y1, std::vector<std::uint32_t>& found) const
	{
		const auto look = [&](std::uint32_t index) {
			const auto& r = all_[index];
			if (r.x0 <= x1 && r.x1 >= x0 && r.y0 <= y1 && r.y1 >= y0)
				found.push_back(index);
		};
		const double left = std::floor(x0 / Size), front = std::floor(y0 / Size), right = std::floor(x1 / Size), back = std::floor(y1 / Size);
		if (!((right - left + 1.0) * (back - front + 1.0) < static_cast<double>(all_.size())))
		{
			for (std::uint32_t index = 0; index < all_.size(); ++index)
				look(index);
			return;
		}
		for (const auto index : wide_)
			look(index);
		for (double y = front; y <= back && !squares_.empty(); ++y)
		{
			for (double x = left; x <= right; ++x)
			{
				if (const auto square = squares_.find(SquareKey(x, y)); square != squares_.end())
				{
					for (const auto index : square->second)
						look(index);
				}
			}
		}
		std::ranges::sort(found);
		found.erase(std::ranges::unique(found).begin(), found.end());
	}
}
