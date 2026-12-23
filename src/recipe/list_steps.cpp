#include "recipe/parallel.h"
#include "recipe/steps.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <tuple>
#include <unordered_map>

namespace gmx::recipe
{
	using curvegeometry::JoinSurface;

	namespace
	{
		constexpr double MostPlace = 1e9;
	}

	double Run::HeightAt(const List& lines, const ByGroup& groups, std::size_t group, double x, double y)
	{
		double sum = 0.0, height = 0.0;
		for (auto j = groups.first[group]; j < groups.first[group + 1]; ++j)
		{
			const double* line = lines.At(groups.order[j]);
			const double dx = line[4] - line[1], dy = line[5] - line[2];
			const double t = std::clamp(((x - line[1]) * dx + (y - line[2]) * dy) / std::max(dx * dx + dy * dy, 1e-9), 0.0, 1.0);
			const double away = std::hypot(x - line[1] - dx * t, y - line[2] - dy * t), half = std::max(line[7], 1.0);
			// most in its middle, and next to nothing off it
			const double in = std::max(0.0, 1.0 - away / half), past = 1.0 + std::max(0.0, away - half) / 16.0;
			const double weight = in * in + 1e-3 / (past * past * past * past);
			sum += weight;
			height += weight * (line[3] + (line[6] - line[3]) * t);
		}
		return height / sum;
	}

	// points: group x y z u v, z set to the height of lines, group ax ay az bx by bz half, by how near their middles they are
	std::uint32_t Run::Heights(List& points, const List& lines)
	{
		std::size_t count, pointGroups;
		if (!GroupsOf(lines, count) || !GroupsOf(points, pointGroups))
			return Fail("a group that's no group");
		const ByGroup groups = Sorted(lines, count);
		ForEach(budget, points.count, 256, [&](std::size_t i) {
			double* p = points.At(static_cast<std::uint32_t>(i));
			const auto g = static_cast<std::size_t>(p[0]);
			if (g < count && groups.first[g] != groups.first[g + 1])
				p[3] = HeightAt(lines, groups, g, p[1], p[2]);
		});
		return points.count;
	}

	// in: x y. out: a b, which are within reach of each other, both ways round
	std::uint32_t Run::Pairs(const List& in, double reach, List& out)
	{
		if (!(reach >= 1.0 && reach <= 8192.0))
			return Fail("reaches too far");
		auto keyOf = [&](double x, double y) {
			const auto cx = static_cast<std::uint32_t>(static_cast<std::int64_t>(std::floor(x / reach))), cy = static_cast<std::uint32_t>(static_cast<std::int64_t>(std::floor(y / reach)));
			return (static_cast<std::uint64_t>(cx) << 32) | cy;
		};
		std::vector<std::pair<std::uint64_t, std::uint32_t>> cells;
		for (std::uint32_t i = 0; i < in.count; ++i)
		{
			const double *p = in.At(i);
			if (!(std::abs(p[0]) < MostPlace && std::abs(p[1]) < MostPlace))
				return Fail("a point too far off");
			cells.push_back({keyOf(p[0], p[1]), i});
		}
		ParallelSort(budget, cells, [](const auto& a, const auto& b) { return a < b; });
		std::vector<Records> parts(in.count);
		ForEach(budget, in.count, 256, [&](std::size_t i) {
			const double* p = in.At(static_cast<std::uint32_t>(i));
			std::vector<std::uint32_t> found;
			for (int dy = -1; dy <= 1; ++dy)
			{
				for (int dx = -1; dx <= 1; ++dx)
				{
					const auto key = keyOf(p[0] + dx * reach, p[1] + dy * reach);
					for (auto it = std::lower_bound(cells.begin(), cells.end(), std::make_pair(key, 0u)); it != cells.end() && it->first == key; ++it)
					{
						const double* q = in.At(it->second);
						if (it->second != i && std::hypot(q[0] - p[0], q[1] - p[1]) <= reach)
							found.push_back(it->second);
					}
				}
			}
			if (!budget.TakeForStep(found.size() * 40))
				return;
			std::sort(found.begin(), found.end());
			for (auto n : found)
				parts[i].insert(parts[i].end(), {static_cast<double>(i) + 1.0, static_cast<double>(n) + 1.0});
		});
		return Gather(parts, 2, out);
	}

	/// By up to three fields, -1 for no more. Those the same stay as they are
	std::uint32_t Run::Sort(List& list, const double* fields)
	{
		std::vector<std::size_t> by;
		for (int i = 0; i < 3; ++i)
		{
			std::size_t field;
			if (Index(fields[i], 0.0, list.stride, field))
				by.push_back(field);
			else if (fields[i] != -1.0)
				return Fail("no such field");
		}
		if (!budget.TakeForStep(static_cast<std::uint64_t>(list.count) * (list.stride + 1) * sizeof(double)))
			return Fail(budget.Why());
		std::vector<std::uint32_t> order(list.count);
		for (std::uint32_t i = 0; i < list.count; ++i)
			order[i] = i;
		// what's no number goes last: an order that makes no sense would send the sort anywhere
		auto compare = [](double a, double b) {
			const bool x = a != a, y = b != b;
			if (x || y)
				return x == y ? 0 : x ? 1 : -1;
			return a < b ? -1 : a > b ? 1 : 0;
		};
		ParallelSort(budget, order, [&](std::uint32_t a, std::uint32_t b) {
			for (auto field : by)
			{
				if (const int way = compare(list.At(a)[field], list.At(b)[field]))
					return way < 0;
			}
			return a < b;
		});
		const Records was(list.data, list.data + static_cast<std::size_t>(list.count) * list.stride);
		for (std::uint32_t i = 0; i < list.count; ++i)
			std::memcpy(list.At(i), &was[static_cast<std::size_t>(order[i]) * list.stride], list.stride * sizeof(double));
		return list.count;
	}

	// points: group x y z u v, triangles: a b c surface, faces: road material top raised
	// A material is 0 for the road's own, 1 for what's beside it, then its sections'
	std::uint32_t Run::Surfaces(const List& points, const List& triangles, const List& faces)
	{
		for (std::uint32_t i = 0; i < points.count; ++i)
		{
			for (int j = 1; j < 6; ++j)
			{
				if (!(std::abs(points.At(i)[j]) < MostPlace))
					return Fail("a point too far off");
			}
		}
		std::size_t index;
		for (std::uint32_t i = 0; i < faces.count; ++i)
		{
			const double* face = faces.At(i);
			const Road* road = RoadOf(face[0]);
			if (!road)
				return Failed;
			if (!Index(face[1], 0.0, 2 + road->materials.size(), index))
				return Fail("no such material");
			if (!(std::abs(face[3]) < MostPlace))
				return Fail("raised too high");
		}
		for (std::uint32_t i = 0; i < triangles.count; ++i)
		{
			const double* t = triangles.At(i);
			for (int j = 0; j < 3; ++j)
			{
				if (!Index(t[j], 1.0, points.count, index))
					return Fail("no such point");
			}
			if (!Index(t[3], 1.0, faces.count, index))
				return Fail("no such surface");
		}

		// a square of the map at a time
		struct Made
		{
			JoinSurface surface;
			std::unordered_map<std::size_t, std::uint32_t> places;
		};
		std::map<std::pair<std::int64_t, std::int64_t>, Made> squares;
		std::size_t face = 0;
		auto finish = [&] {
			for (auto& [square, made] : squares)
				made_[RoadOf(faces.At(static_cast<std::uint32_t>(face))[0])->curve].surfaces.push_back(std::move(made.surface));
			squares.clear();
		};
		for (std::uint32_t i = 0; i < triangles.count; ++i)
		{
			const double* t = triangles.At(i);
			if (const auto next = static_cast<std::size_t>(t[3]) - 1; next != face)
			{
				finish();
				face = next;
			}
			const double* q = faces.At(static_cast<std::uint32_t>(face));
			const Road& road = *RoadOf(q[0]);
			auto pointOf = [&](int j) { return points.At(static_cast<std::uint32_t>(t[j]) - 1); };
			DVector middle(0, 0, 0);
			for (int j = 0; j < 3; ++j)
				middle = middle + DVector(pointOf(j)[1], pointOf(j)[2], pointOf(j)[3]) * (1.0 / 3.0);
			if (only_ && !only_->Has(middle.x, middle.y))
				continue;
			const std::pair square(static_cast<std::int64_t>(std::floor(middle.x / Roads::Cell)), static_cast<std::int64_t>(std::floor(middle.y / Roads::Cell)));
			const auto [it, fresh] = squares.try_emplace(square);
			auto& [surface, places] = it->second;
			const bool top = q[2] != 0.0;
			if (fresh)
			{
				const auto material = static_cast<std::size_t>(q[1]);
				surface.nSpline = road.spline;
				surface.material = material == 0 ? std::string() : material == 1 ? road.sideMaterial : road.materials[material - 2];
				surface.bTop = top;
				surface.flRaised = q[3];
				surface.ground = middle + DVector(0, 0, road.down - q[3]);
			}
			// a top's texels are from its square's corner: small numbers
			const double u0 = top ? static_cast<double>(square.first) * Roads::Cell : 0.0, v0 = top ? static_cast<double>(square.second) * Roads::Cell : 0.0;
			for (int j = 0; j < 3; ++j)
			{
				const double* p = pointOf(j);
				const auto [place, isNew] = places.emplace(static_cast<std::size_t>(t[j]), static_cast<std::uint32_t>(surface.vertices.size()));
				if (isNew)
				{
					surface.vertices.push_back(DVector(p[1], p[2], p[3]));
					surface.coords.push_back({p[4] - u0, p[5] - v0});
				}
				surface.triangles.push_back(place->second);
			}
		}
		finish();
		return triangles.count;
	}

	namespace
	{
		template <class T>
		auto& Of(std::vector<T>& bySpline, std::uint32_t spline)
		{
			bySpline.resize(std::max<std::size_t>(bySpline.size(), spline + 1));
			return bySpline[spline];
		}
	}

	template <class Fn>
	void Run::Within(const Road& road, double from, double to, Fn&& fn) const
	{
		from = std::max(from, road.From());
		to = std::min(to, road.To());
		if (!only_)
		{
			if (from < to)
				fn(from, to);
			return;
		}
		auto next = std::upper_bound(road.rows.begin(), road.rows.end(), from, [](double d, const curvegeometry::Row& row) { return d < row.flDistance; });
		for (auto row = next == road.rows.begin() ? next : next - 1; row + 1 < road.rows.end() && row->flDistance < to; ++row)
		{
			// the same numbers whichever square this is
			const auto &a = *row, &b = *(row + 1);
			double t0 = 0.0, t1 = 1.0;
			auto clip = [&](double at, double way, double low, double high) {
				if (std::abs(way) < 1e-9)
				{
					if (!(at >= low && at < high))
						t1 = -1.0;
					return;
				}
				const double u = (low - at) / way, v = (high - at) / way;
				t0 = std::max(t0, std::min(u, v));
				t1 = std::min(t1, std::max(u, v));
			};
			clip(a.position.x, b.position.x - a.position.x, only_->x0, only_->x1);
			clip(a.position.y, b.position.y - a.position.y, only_->y0, only_->y1);
			const double length = b.flDistance - a.flDistance;
			const double first = std::max(from, a.flDistance + length * t0), last = std::min(to, t1 >= 1.0 ? b.flDistance : a.flDistance + length * t1);
			if (t1 > t0 && last > first)
				fn(first, last);
		}
	}

	// road from to: a stretch of it that isn't there
	std::uint32_t Run::Cuts(const List& in)
	{
		for (std::uint32_t i = 0; i < in.count; ++i)
		{
			const double* cut = in.At(i);
			const Road* road = RoadOf(cut[0]);
			if (!road)
				return Failed;
			if (!(std::abs(cut[1]) < MostPlace && std::abs(cut[2]) < MostPlace))
				return Fail("a cut too far off");
			if (cut[2] - cut[1] > 1e-3)
				Within(*road, cut[1], cut[2], [&](double from, double to) { Of(made_[road->curve].cuts, road->spline).push_back({from, to}); });
		}
		return in.count;
	}

	// road from to side: a stretch of what's beside it left out, -1 or 1 for its left or right, or a section and 2
	std::uint32_t Run::Gaps(const List& in)
	{
		for (std::uint32_t i = 0; i < in.count; ++i)
		{
			const double* gap = in.At(i);
			const Road* road = RoadOf(gap[0]);
			if (!road)
				return Failed;
			if (!(std::abs(gap[1]) < MostPlace && std::abs(gap[2]) < MostPlace))
				return Fail("a gap too far off");
			std::uint32_t section;
			if (gap[3] == -1.0 || gap[3] == 1.0)
			{
				const bool right = gap[3] > 0.0;
				if (road->wide[right] <= 0.0)
					continue;
				section = road->sideSection[right];
			}
			else
			{
				std::size_t index;
				if (!Index(gap[3], 2.0, road->materials.size(), index))
					return Fail("no such section");
				section = static_cast<std::uint32_t>(index);
			}
			if (gap[2] - gap[1] > 1e-3)
				Within(*road, gap[1], gap[2], [&](double from, double to) { Of(made_[road->curve].gaps, road->spline).push_back({section, from, to}); });
		}
		return in.count;
	}

	// road last tx ty tz ux uy uz mx my: the frame an end takes to meet another's. The road has it from here on
	std::uint32_t Run::Ends(const List& in)
	{
		for (std::uint32_t i = 0; i < in.count; ++i)
		{
			const double* q = in.At(i);
			std::size_t index;
			if (!Index(q[0], 1.0, roads.Count(), index))
				return Fail("no such road");
			for (int j = 2; j < 10; ++j)
			{
				if (!(std::abs(q[j]) < 1e6))
					return Fail("no such direction");
			}
			Road& road = roads[index];
			const bool last = q[1] != 0.0;
			const curvegeometry::CurveJoins::End end = {DVector(q[2], q[3], q[4]), DVector(q[5], q[6], q[7]), DVector(q[8], q[9], 0)};
			auto& row = last ? road.rows.back() : road.rows.front();
			if (!only_ || only_->Has(row.position.x, row.position.y))
				Of(made_[road.curve].ends, road.spline)[last] = end;
			curvegeometry::detail::TurnEnd(row, end, last);
		}
		return in.count;
	}
}
