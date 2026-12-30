#include "gmx/liquid/river.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace gmx::liquid
{
	namespace
	{
		/// The furthest rows are apart
		constexpr double Spacing = 256.0;
		/// A steeper way down than it's long, and this far, is a fall
		constexpr double LeastFall = 48.0;

		struct Way
		{
			double x = 0.0, y = 0.0;
		};

		double Length(const RiverPoint& a, const RiverPoint& b)
		{
			return std::hypot(b.x - a.x, b.y - a.y);
		}

		/// Level, zero for two over each other
		Way Between(const RiverPoint& a, const RiverPoint& b)
		{
			const double length = Length(a, b);
			return length > 1e-6 ? Way{(b.x - a.x) / length, (b.y - a.y) / length} : Way{};
		}

		RiverPoint Along(const RiverPoint& a, const RiverPoint& b, double share)
		{
			return {a.x + (b.x - a.x) * share, a.y + (b.y - a.y) * share, a.z + (b.z - a.z) * share, a.radius + (b.radius - a.radius) * share};
		}

		/// Whether the points between two of them are close to a straight way
		bool Straight(const std::vector<RiverPoint>& points, std::size_t first, std::size_t last, double width)
		{
			const auto &a = points[first], &b = points[last];
			const double length = Length(a, b);
			for (std::size_t i = first + 1; i < last; ++i)
			{
				const auto& p = points[i];
				const double share = length > 0.0 ? std::clamp(((p.x - a.x) * (b.x - a.x) + (p.y - a.y) * (b.y - a.y)) / (length * length), 0.0, 1.0) : 0.0;
				const auto there = Along(a, b, share);
				if (Length(p, there) > std::max(1.0, width * p.radius / 64.0) || std::abs(p.z - there.z) > 0.5 || std::abs(p.radius - there.radius) * width > 1.0)
					return false;
			}
			return true;
		}
	}

	River RiverOf(std::vector<RiverPoint> points, const RiverSettings& settings)
	{
		River river;
		points.erase(std::unique(points.begin(), points.end(), [](const RiverPoint& a, const RiverPoint& b) { return Length(a, b) < 0.01 && std::abs(a.z - b.z) < 0.01; }), points.end());
		if (points.size() < 2)
			return river;
		if (settings.downstream && points.front().z < points.back().z)
			std::reverse(points.begin(), points.end());
		const double width = std::max(settings.width, 1.0);

		// where they are, and whether it falls from there to the next
		std::vector<std::pair<RiverPoint, bool>> places;
		for (std::size_t i = 0; i + 1 < points.size();)
		{
			const auto falls = [&](std::size_t k) { return points[k].z - points[k + 1].z > Length(points[k], points[k + 1]); };
			std::size_t next = i;
			while (next + 1 < points.size() && falls(next))
				++next;
			if (next > i && points[i].z - points[next].z >= LeastFall)
			{
				places.emplace_back(points[i], true);
				i = next;
				continue;
			}
			next = i + 1;
			while (next + 1 < points.size() && !falls(next) && Length(points[i], points[next + 1]) <= Spacing && Straight(points, i, next + 1, width))
				++next;
			const int parts = std::max(static_cast<int>(std::ceil(Length(points[i], points[next]) / Spacing)), 1);
			for (int part = 0; part < parts; ++part)
				places.emplace_back(Along(points[i], points[next], static_cast<double>(part) / parts), false);
			i = next;
		}
		places.emplace_back(points.back(), false);

		const std::size_t count = places.size();
		double along = 0.0, fall = 0.0, long_ = 0.0;
		for (std::size_t i = 0; i < count; ++i)
		{
			const auto& [p, drop] = places[i];
			// the way the water comes from at a lip, the way it goes on where it lands
			const bool from = i > 0, to = i + 1 < count, landed = from && places[i - 1].second;
			Way in = from ? Between(places[i - 1].first, p) : Way{}, out = to ? Between(p, places[i + 1].first) : Way{};
			if (from && !landed && (drop || !to))
				out = in;
			else if (to && !drop && (landed || !from))
				in = out;
			Way sum{in.x + out.x, in.y + out.y};
			const double size = std::hypot(sum.x, sum.y);
			if (size < 1e-6)
				sum = in.x == 0.0 && in.y == 0.0 ? Way{1.0, 0.0} : in;
			RiverRow row{};
			row.x = p.x, row.y = p.y, row.z = p.z;
			row.turn = std::atan2(sum.y, sum.x);
			// it stays as wide round a bend
			row.width = std::max(width * p.radius, 1.0) / std::max(size * 0.5, 0.7);
			row.along = along;
			row.drop = drop;
			river.rows.push_back(row);
			if (!to)
				break;
			const auto& next = places[i + 1].first;
			const double length = Length(p, next);
			along += length;
			if (drop)
				continue;
			fall += p.z - next.z;
			long_ += length;
			if (river.up < 0 && next.z > p.z + 0.5)
				river.up = static_cast<int>(i);
		}

		// The same water goes through everywhere: where it's narrower or steeper it's faster (Manning's formula)
		const double own = long_ > 0.0 ? fall / long_ : 0.0;
		std::size_t first = 0;
		for (std::size_t i = 0; i < count; ++i)
		{
			auto& row = river.rows[i];
			if (i && river.rows[i - 1].drop)
				first = i;
			std::size_t low = i, high = i;
			const double wide = width * places[i].first.radius, reach = std::max(2.0 * wide, 512.0);
			while (low > first && row.along - river.rows[low - 1].along <= reach)
				--low;
			while (high + 1 < count && !river.rows[high].drop && river.rows[high + 1].along - row.along <= reach)
				++high;
			const double length = river.rows[high].along - river.rows[low].along, slope = length > 0.0 ? (river.rows[low].z - river.rows[high].z) / length : own;
			const double k = std::max(wide, 1.0) / width * (own > 1e-6 ? std::sqrt(std::clamp(slope / own, 1.0 / 64.0, 64.0)) : 1.0);
			row.depth = settings.depth * std::clamp(std::pow(k, -0.6), 0.25, 4.0);
			row.speed = std::clamp(width / std::max(wide, 1.0) * std::pow(k, 0.6), 0.25, 4.0);
		}
		return river;
	}
}
