#include "gmx/liquid/surface.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace gmx::liquid
{
	namespace
	{
		constexpr double Far = std::numeric_limits<double>::infinity();

		bool Overlap(const Box& a, const Box& b)
		{
			for (int axis = 0; axis < 3; ++axis)
			{
				if (!(a.min[axis] <= b.max[axis] && a.max[axis] >= b.min[axis]))
					return false;
			}
			return true;
		}

		bool Nearer(const Place& a, const Place& b, double z)
		{
			return std::abs(a.surface - z) < std::abs(b.surface - z);
		}
	}

	Surface::Surface(const std::array<double, 3>& corner, recipe::LiquidSurface made) : corner_(corner), made_(std::move(made))
	{
		double low[3]{Far, Far, Far}, high[3]{-Far, -Far, -Far};
		for (const auto& triangle : made_.triangles)
		{
			for (const auto c : triangle.corners)
			{
				const auto& p = made_.corners[c];
				const double at[3]{p.x, p.y, p.z};
				for (int axis = 0; axis < 3; ++axis)
				{
					low[axis] = std::min(low[axis], axis == 2 ? at[axis] - p.depth : at[axis]);
					high[axis] = std::max(high[axis], at[axis]);
				}
			}
		}
		for (const auto& p : made_.points)
		{
			const double at[3]{p.x, p.y, p.z}, wide[3]{p.width * 0.5, p.width * 0.5, 0.0};
			for (int axis = 0; axis < 3; ++axis)
			{
				low[axis] = std::min(low[axis], at[axis] - wide[axis]);
				high[axis] = std::max(high[axis], at[axis] + wide[axis]);
			}
		}
		for (int axis = 0; axis < 3; ++axis)
		{
			bounds_.min[axis] = corner_[axis] + low[axis];
			bounds_.max[axis] = corner_[axis] + high[axis];
		}
		if (made_.triangles.empty())
			return;

		first_.assign(Across * Across + 1, 0);
		for (int axis = 0; axis < 2; ++axis)
			cell_[axis] = std::max((high[axis] - low[axis]) / Across, 1.0);
		std::vector<std::array<int, 4>> reach(made_.triangles.size());
		for (std::size_t t = 0; t < reach.size(); ++t)
		{
			const auto& c = made_.triangles[t].corners;
			const auto [x0, x1] = std::minmax({made_.corners[c[0]].x, made_.corners[c[1]].x, made_.corners[c[2]].x});
			const auto [y0, y1] = std::minmax({made_.corners[c[0]].y, made_.corners[c[1]].y, made_.corners[c[2]].y});
			reach[t] = {CellOf(corner_[0] + x0, 0), CellOf(corner_[1] + y0, 1), CellOf(corner_[0] + x1, 0), CellOf(corner_[1] + y1, 1)};
			for (int y = reach[t][1]; y <= reach[t][3]; ++y)
			{
				for (int x = reach[t][0]; x <= reach[t][2]; ++x)
					++first_[static_cast<std::size_t>(y * Across + x + 1)];
			}
		}
		for (std::size_t n = 0; n + 1 < first_.size(); ++n)
			first_[n + 1] += first_[n];
		triangles_.resize(first_.back());
		auto next = first_;
		for (std::size_t t = 0; t < reach.size(); ++t)
		{
			for (int y = reach[t][1]; y <= reach[t][3]; ++y)
			{
				for (int x = reach[t][0]; x <= reach[t][2]; ++x)
					triangles_[next[static_cast<std::size_t>(y * Across + x)]++] = static_cast<std::uint32_t>(t);
			}
		}
	}

	int Surface::CellOf(double at, int axis) const
	{
		return static_cast<int>(std::clamp((at - bounds_.min[axis]) / cell_[axis], 0.0, Across - 1.0));
	}

	void Surface::Near(double x0, double y0, double x1, double y1, std::vector<std::uint32_t>& triangles) const
	{
		triangles.clear();
		if (triangles_.empty() || !(x0 <= bounds_.max[0] && x1 >= bounds_.min[0] && y0 <= bounds_.max[1] && y1 >= bounds_.min[1]))
			return;
		const int left = CellOf(x0, 0), right = CellOf(x1, 0);
		for (int y = CellOf(y0, 1), last = CellOf(y1, 1); y <= last; ++y)
		{
			const auto from = triangles_.begin();
			triangles.insert(triangles.end(), from + first_[static_cast<std::size_t>(y * Across + left)], from + first_[static_cast<std::size_t>(y * Across + right + 1)]);
		}
		std::ranges::sort(triangles);
		triangles.erase(std::ranges::unique(triangles).begin(), triangles.end());
		std::erase_if(triangles, [&](std::uint32_t t) {
			const auto& c = made_.triangles[t].corners;
			const auto [low, high] = std::minmax({made_.corners[c[0]].x, made_.corners[c[1]].x, made_.corners[c[2]].x});
			const auto [front, back] = std::minmax({made_.corners[c[0]].y, made_.corners[c[1]].y, made_.corners[c[2]].y});
			return corner_[0] + low > x1 || corner_[0] + high < x0 || corner_[1] + front > y1 || corner_[1] + back < y0;
		});
	}

	bool Surface::On(std::uint32_t index, double x, double y, Place& place) const
	{
		const auto& triangle = made_.triangles[index];
		const auto &a = made_.corners[triangle.corners[0]], &b = made_.corners[triangle.corners[1]], &c = made_.corners[triangle.corners[2]];
		const double px = x - corner_[0] - a.x, py = y - corner_[1] - a.y;
		const double abx = double{b.x} - a.x, aby = double{b.y} - a.y, acx = double{c.x} - a.x, acy = double{c.y} - a.y;
		const double whole = abx * acy - aby * acx;
		if (!(whole > 0.0))
			return false;
		const double u = (px * acy - py * acx) / whole, v = (abx * py - aby * px) / whole;
		// the next one has what's just past this one's edge
		constexpr double Edge = -1e-6;
		if (u < Edge || v < Edge || u + v > 1.0 - Edge)
			return false;
		const auto mix = [&](double p, double q, double r) { return p + (q - p) * u + (r - p) * v; };
		const double up = double{b.z} - a.z, more = double{c.z} - a.z;
		place = {corner_[2] + mix(a.z, b.z, c.z), mix(a.depth, b.depth, c.depth), {mix(a.flow[0], b.flow[0], c.flow[0]), mix(a.flow[1], b.flow[1], c.flow[1])},
			{(up * acy - more * aby) / whole, (more * abx - up * acx) / whole}, triangle.body, triangle.other};
		if (triangle.other != recipe::NoLiquid)
		{
			const double by = double{b.share} - a.share, and_ = double{c.share} - a.share;
			place.share = std::clamp(mix(a.share, b.share, c.share), 0.0, 1.0);
			place.shareSlope[0] = (by * acy - and_ * aby) / whole;
			place.shareSlope[1] = (and_ * abx - by * acx) / whole;
		}
		return true;
	}

	bool Surface::At(double x, double y, double z, Place& place, std::uint32_t body) const
	{
		bool found = false;
		Each(x, y, [&](const Place& here) {
			if ((body == recipe::NoLiquid || here.body == body) && (!found || Nearer(here, place, z)))
			{
				place = here;
				found = true;
			}
		});
		return found;
	}

	std::size_t Surface::Bytes() const
	{
		const auto of = [](const recipe::LiquidSurface& s) {
			return s.corners.capacity() * sizeof(s.corners[0]) + s.triangles.capacity() * sizeof(s.triangles[0]) + s.drops.capacity() * sizeof(s.drops[0]) + s.points.capacity() * sizeof(s.points[0]);
		};
		return of(made_) + of(far) + (first_.capacity() + triangles_.capacity()) * sizeof(std::uint32_t);
	}

	void Surfaces::Add(std::int32_t x, std::int32_t y, std::shared_ptr<const Surface> surface)
	{
		const auto& bounds = surface->Bounds();
		const double corner[2]{x * Size, y * Size};
		for (int axis = 0; axis < 2; ++axis)
			past_ = std::max({past_, corner[axis] - bounds.min[axis], bounds.max[axis] - corner[axis] - Size});
		squares_.emplace(std::pair(y, x), static_cast<std::uint32_t>(all_.size()));
		all_.push_back(std::move(surface));
	}

	void Surfaces::Near(const Box& box, const std::function<void(const Surface&)>& each) const
	{
		const auto look = [&](std::uint32_t n) {
			if (Overlap(all_[n]->Bounds(), box))
				each(*all_[n]);
		};
		const double x0 = std::floor((box.min[0] - past_) / Size), y0 = std::floor((box.min[1] - past_) / Size);
		const double x1 = std::floor((box.max[0] + past_) / Size), y1 = std::floor((box.max[1] + past_) / Size);
		// a long way has more squares in it than there are
		if (!((x1 - x0 + 1.0) * (y1 - y0 + 1.0) < static_cast<double>(all_.size())))
		{
			for (std::uint32_t n = 0; n < all_.size(); ++n)
				look(n);
			return;
		}
		for (double y = y0; y <= y1; ++y)
		{
			for (double x = x0; x <= x1; ++x)
			{
				if (std::abs(x) > 2e9 || std::abs(y) > 2e9)
					continue;
				const auto [first, last] = squares_.equal_range({static_cast<std::int32_t>(y), static_cast<std::int32_t>(x)});
				for (auto at = first; at != last; ++at)
					look(at->second);
			}
		}
	}

	bool Surfaces::Any(const Box& box) const
	{
		bool any = false;
		Near(box, [&](const Surface&) { any = true; });
		return any;
	}

	bool Surfaces::At(double x, double y, double z, Place& place) const
	{
		bool found = false;
		Near({{x, y, -Far}, {x, y, Far}}, [&](const Surface& surface) {
			if (Place here; surface.At(x, y, z, here) && (!found || Nearer(here, place, z)))
			{
				place = here;
				found = true;
			}
		});
		return found;
	}

	std::size_t Surfaces::Bytes() const
	{
		std::size_t bytes = 0;
		for (const auto& surface : all_)
			bytes += surface->Bytes();
		return bytes;
	}
}
