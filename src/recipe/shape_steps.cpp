#include "recipe/parallel.h"
#include "recipe/steps.h"

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <map>
#include <tuple>

namespace gmx::recipe
{
	using namespace Clipper2Lib;
	using curvegeometry::Row;

	namespace
	{
		constexpr double MostPlace = 1e9, MostAcross = 1e5;

		std::int64_t CornerOf(double v) { return static_cast<std::int64_t>(std::floor(v / Roads::Cell) * Roads::Cell * Fine); }

		Point64 Snap(double x, double y, const Point64& at)
		{
			return Point64(std::llround(x * Fine) - at.x, std::llround(y * Fine) - at.y);
		}

		/// Anticlockwise, and nothing for one with no area
		void AddRing(Shape& shape, Path64 path)
		{
			const double area = Area(path);
			if (path.size() < 3 || std::abs(area) < 16.0)
				return;
			if (area < 0.0)
				std::reverse(path.begin(), path.end());
			shape.paths.push_back(std::move(path));
		}

		/// By its first point
		void SetCorner(Shape& shape, const DVector& p)
		{
			if (shape.paths.empty() && shape.at == Point64(0, 0))
				shape.at = Point64(CornerOf(p.x), CornerOf(p.y));
		}

		void AddRing(Shape& shape, std::initializer_list<DVector> points)
		{
			SetCorner(shape, *points.begin());
			Path64 path;
			for (const DVector& p : points)
				path.push_back(Snap(p.x, p.y, shape.at));
			AddRing(shape, std::move(path));
		}

		/// Its paths from another corner
		Paths64 From(const Shape& shape, const Point64& at)
		{
			Paths64 paths = shape.paths;
			if (shape.at == at)
				return paths;
			for (auto& path : paths)
			{
				for (auto& p : path)
				{
					p.x += shape.at.x - at.x;
					p.y += shape.at.y - at.y;
				}
			}
			return paths;
		}

		/// Without points on a line, or pieces too small to see
		void Tidy(Paths64& paths)
		{
			paths = Union(SimplifyPaths(paths, Fine / 64.0), FillRule::NonZero);
			std::erase_if(paths, [](const Path64& path) { return std::abs(Area(path)) < Fine * Fine * 0.5; });
		}

		/// How many pieces an edge goes in, none over longest. One if it's as straight with none, unless always
		template <class Fn>
		double PiecesIn(double ax, double ay, double bx, double by, double longest, bool always, const Fn& heightOf, const Budget& budget)
		{
			const double pieces = longest > 1.0 ? std::ceil(std::hypot(bx - ax, by - ay) / longest) : 1.0;
			if (!(pieces > 1.0))
				return 1.0;
			if (always || pieces > 1e4)
				return pieces;
			// the same both ways round
			if (std::tie(bx, by) < std::tie(ax, ay))
			{
				std::swap(ax, bx);
				std::swap(ay, by);
			}
			const double za = heightOf(ax, ay), zb = heightOf(bx, by);
			for (double j = 1.0; j < pieces && !budget.Stopped(); ++j)
			{
				const double t = j / pieces;
				if (std::abs(heightOf(ax + (bx - ax) * t, ay + (by - ay) * t) - za - (zb - za) * t) > 0.5)
					return pieces;
			}
			return 1.0;
		}

		constexpr std::size_t MostCorners = 200000;

		std::size_t CornersOf(const Paths64& paths)
		{
			std::size_t count = 0;
			for (const auto& path : paths)
				count += path.size();
			return count;
		}

		/// Whether there's memory for joining or cutting them. Clipper takes some for each crossing, and can't be stopped
		bool Fits(const Paths64& a, const Paths64& b, Budget& budget)
		{
			const std::size_t corners = CornersOf(a) + CornersOf(b);
			if (corners < 1000)
				return !budget.Stopped();
			constexpr std::uint64_t EachCorner = 200, EachCrossing = 300;
			struct Edge
			{
				std::int64_t x0, x1, y0, y1;
			};
			std::vector<Edge> edges;
			edges.reserve(corners);
			for (const Paths64* paths : {&a, &b})
			{
				for (const auto& path : *paths)
				{
					for (std::size_t i = 0; i < path.size(); ++i)
					{
						const Point64 &p = path[i], &q = path[(i + 1) % path.size()];
						edges.push_back({std::min(p.x, q.x), std::max(p.x, q.x), std::min(p.y, q.y), std::max(p.y, q.y)});
					}
				}
			}
			std::sort(edges.begin(), edges.end(), [](const Edge& p, const Edge& q) { return p.x0 < q.x0; });
			if (!budget.TakeForStep(corners * EachCorner))
				return false;
			// from left to right, against those that aren't past yet
			std::vector<const Edge*> on;
			std::uint64_t crossings = 0;
			for (std::size_t i = 0; i < edges.size(); ++i)
			{
				const Edge& edge = edges[i];
				std::size_t kept = 0;
				for (const Edge* other : on)
				{
					if (other->x1 < edge.x0)
						continue;
					on[kept++] = other;
					crossings += other->y0 <= edge.y1 && other->y1 >= edge.y0;
				}
				on.resize(kept);
				on.push_back(&edge);
				if (i % 256 == 255 || i + 1 == edges.size())
				{
					if (!budget.TakeForStep(crossings * EachCrossing) || budget.Stopped())
						return false;
					crossings = 0;
				}
			}
			return true;
		}

		/// All of them joined, half and half. Clipper takes minutes over thousands on one spot, and can't be stopped
		Paths64 Joined(const Paths64& paths, std::size_t first, std::size_t last, Budget& budget)
		{
			if (last - first <= 64)
			{
				const Paths64 some(paths.begin() + static_cast<std::ptrdiff_t>(first), paths.begin() + static_cast<std::ptrdiff_t>(last));
				return Fits(some, {}, budget) ? Union(some, FillRule::NonZero) : Paths64();
			}
			const std::size_t middle = (first + last) / 2;
			const Paths64 a = Joined(paths, first, middle, budget), b = Joined(paths, middle, last, budget);
			return Fits(a, b, budget) ? Union(a, b, FillRule::NonZero) : Paths64();
		}

		DVector Turned(const DVector& v, double angle)
		{
			const double c = std::cos(angle), s = std::sin(angle);
			return DVector(v.x * c - v.y * s, v.x * s + v.y * c, 0);
		}
	}

	// group road from to low high: a road's surface between two distances and two places across it. As it's swept, or
	// rounded: whole between its bends, the outside of those round
	std::uint32_t Run::Strips(const List& in, bool rounded)
	{
		std::size_t count;
		if (!GroupsOf(in, count))
			return Fail("a group that's no group");
		for (std::uint32_t i = 0; i < in.count; ++i)
		{
			const double* strip = in.At(i);
			if (!RoadOf(strip[1]))
				return Failed;
			if (!(std::abs(strip[4]) < MostAcross && std::abs(strip[5]) < MostAcross))
				return Fail("a strip too far off its road");
		}
		Shapes out(count);
		const ByGroup groups = Sorted(in, count);
		ForEach(budget, count, 16, [&](std::size_t g) {
			for (auto i = groups.first[g]; i < groups.first[g + 1]; ++i)
			{
				const double* strip = in.At(groups.order[i]);
				const Road& road = roads[static_cast<std::size_t>(strip[1]) - 1];
				const double from = std::max(strip[2], road.From()), to = std::min(strip[3], road.To()), low = strip[4], high = strip[5];
				if (!(to - from > 1e-3))
					continue;

				std::vector<Row> rows = {road.At(from)};
				auto next = std::upper_bound(road.rows.begin(), road.rows.end(), from + 1e-3, [](double d, const Row& row) { return d < row.flDistance; });
				for (; next != road.rows.end() && next->flDistance < to - 1e-3; ++next)
					rows.push_back(*next);
				rows.push_back(road.At(to));

				const Row& start = road.rows.front();
				const double side = start.right.x * start.tangent.y - start.right.y * start.tangent.x < 0.0 ? -1.0 : 1.0;
				const double inner = std::clamp(0.0, std::min(low, high), std::max(low, high));
				auto at = [&](const Row& row, const DVector& right, double across) {
					return row.position + (right * across + row.up * road.deckY) * row.flRadius;
				};
				// its outline, while each stretch goes on from the one before and none is turned over
				Path64 lows, highs;
				double way = 0.0;
				auto finish = [&] {
					lows.insert(lows.end(), highs.rbegin(), highs.rend());
					AddRing(out[g], std::move(lows));
					lows.clear();
					highs.clear();
				};
				DVector turned(0, 0, 0);
				for (std::size_t j = 1; j < rows.size(); ++j)
				{
					const Row &a = rows[j - 1], &b = rows[j];
					const double wx = b.position.x - a.position.x, wy = b.position.y - a.position.y, length = std::hypot(wx, wy);
					if (length < 1e-6)
						continue;
					const DVector across(wy / length * side, -wx / length * side, 0);
					// its ends are its own
					const DVector rightA = !rounded || j == 1 ? a.right : across, rightB = !rounded || j + 1 == rows.size() ? b.right : across;
					const DVector p[4] = {at(a, rightA, low), at(a, rightA, high), at(b, rightB, high), at(b, rightB, low)};
					if (lows.empty())
						SetCorner(out[g], p[0]);
					Path64 q;
					for (const DVector& corner : p)
						q.push_back(Snap(corner.x, corner.y, out[g].at));
					const auto turn0 = Turn(q[0], q[1], q[2]), turn1 = Turn(q[0], q[2], q[3]);
					if ((turn0 > 0) != (turn1 > 0) || turn0 == 0 || turn1 == 0)
					{
						// a triangle each: a sharp bend turned one over
						finish();
						AddRing(out[g], Path64{q[0], q[1], q[2]});
						AddRing(out[g], Path64{q[0], q[2], q[3]});
					}
					else
					{
						if (!lows.empty() && (lows.back() != q[0] || highs.back() != q[1] || (turn0 > 0) != (way > 0.0)))
							finish();
						if (lows.empty())
						{
							lows.push_back(q[0]);
							highs.push_back(q[1]);
							way = turn0 > 0 ? 1.0 : -1.0;
						}
						lows.push_back(q[3]);
						highs.push_back(q[2]);
					}

					const double dot = turned.x * rightA.x + turned.y * rightA.y;
					if (rounded && turned.Length() > 0.0 && dot < 0.99999)
					{
						const double angle = std::atan2(turned.x * rightA.y - turned.y * rightA.x, dot);
						const int parts = std::max(1, static_cast<int>(std::ceil(std::abs(angle) / 0.3)));
						for (double x : {low, high})
						{
							DVector was = turned;
							for (int k = 1; k <= parts; ++k)
							{
								const DVector is = Turned(turned, angle * k / parts);
								AddRing(out[g], {at(a, was, inner), at(a, was, x), at(a, is, x)});
								was = is;
							}
						}
					}
					turned = rightB;
				}
				finish();
			}
			out[g].paths = Joined(out[g].paths, 0, out[g].paths.size(), budget);
		});
		return Keep(std::move(out));
	}

	// group ring x y: polygons, a corner each
	std::uint32_t Run::Rings(const List& in)
	{
		std::size_t count;
		if (!GroupsOf(in, count))
			return Fail("a group that's no group");
		for (std::uint32_t i = 0; i < in.count; ++i)
		{
			if (!(std::abs(in.At(i)[2]) < MostPlace && std::abs(in.At(i)[3]) < MostPlace))
				return Fail("a corner too far off");
		}
		Shapes out(count);
		const ByGroup groups = Sorted(in, count);
		ForEach(budget, count, 16, [&](std::size_t g) {
			Shape& shape = out[g];
			Path64 path;
			double ring = 0.0;
			for (auto i = groups.first[g]; i < groups.first[g + 1]; ++i)
			{
				const double* corner = in.At(groups.order[i]);
				if (i == groups.first[g])
					shape.at = Point64(CornerOf(corner[2]), CornerOf(corner[3]));
				else if (corner[1] != ring)
				{
					AddRing(shape, std::move(path));
					path.clear();
				}
				ring = corner[1];
				path.push_back(Snap(corner[2], corner[3], shape.at));
			}
			AddRing(shape, std::move(path));
			shape.paths = Joined(shape.paths, 0, shape.paths.size(), budget);
		});
		return Keep(std::move(out));
	}

	std::uint32_t Run::Combine(Step step, double numberA, double numberB)
	{
		const Shapes *a = ShapesOf(numberA), *b = ShapesOf(numberB);
		if (!a || !b)
			return Failed;
		static const Shape Nothing;
		for (const Shapes* shapes : {a, b})
		{
			for (const Shape& shape : *shapes)
			{
				if (CornersOf(shape.paths) > MostCorners)
					return Fail("a shape with too many corners");
			}
		}
		Shapes out(step == Step::Join ? std::max(a->size(), b->size()) : a->size());
		ForEach(budget, out.size(), 16, [&](std::size_t g) {
			const Shape &p = g < a->size() ? (*a)[g] : Nothing, &q = g < b->size() ? (*b)[g] : Nothing;
			if (p.Empty() || q.Empty())
			{
				if (step == Step::Join)
					out[g] = p.Empty() ? q : p;
				else if (step == Step::Cut)
					out[g] = p;
				return;
			}
			out[g].at = p.at;
			const Paths64 other = From(q, p.at);
			auto& paths = out[g].paths;
			if (!Fits(p.paths, other, budget))
				return;
			if (step == Step::Join)
				paths = Union(p.paths, other, FillRule::NonZero);
			else if (step == Step::Cut)
				paths = Difference(p.paths, other, FillRule::NonZero);
			else
				paths = Intersect(p.paths, other, FillRule::NonZero);
			Tidy(paths);
		});
		return Keep(std::move(out));
	}

	/// Inner corners rounded, all by one radius or each group by its own
	std::uint32_t Run::Round(double number, double radius, const List* radii)
	{
		const Shapes* shapes = ShapesOf(number);
		if (!shapes)
			return Failed;
		Shapes out = *shapes;
		ForEach(budget, out.size(), 16, [&](std::size_t g) {
			const double r = !radii ? radius : g >= 1 && g <= radii->count ? radii->At(static_cast<std::uint32_t>(g - 1))[0] : 0.0;
			auto& paths = out[g].paths;
			if (paths.empty() || !(r > 0.5 && r < 1e4) || !Fits(paths, {}, budget))
				return;
			const Paths64 grown = InflatePaths(paths, r * Fine, JoinType::Round, EndType::Polygon, 2.0, 1.0 * Fine);
			const Paths64 back = InflatePaths(grown, -r * Fine, JoinType::Round, EndType::Polygon, 2.0, 2.0 * Fine);
			if (!Fits(paths, back, budget))
				return;
			paths = Union(paths, back, FillRule::NonZero);
			Tidy(paths);
		});
		return Keep(std::move(out));
	}

	// Without the points less than off from the line past them
	std::uint32_t Run::Simple(double number, double off)
	{
		const Shapes* shapes = ShapesOf(number);
		if (!shapes)
			return Failed;
		if (!(off >= 0.0 && off < 1e4))
			return Fail("a distance out of reach");
		Shapes out = *shapes;
		ForEach(budget, out.size(), 64, [&](std::size_t g) {
			auto& paths = out[g].paths;
			if (paths.empty())
				return;
			paths = SimplifyPaths(paths, off * Fine);
			Tidy(paths);
		});
		return Keep(std::move(out));
	}

	// group ax ay bx by, anticlockwise round what's filled and no longer than longest, but for those straight along heights.
	// Or corners: group ring x y
	std::uint32_t Run::Edges(double number, double longest, List& out, bool corners, const List* heights)
	{
		const Shapes* shapes = ShapesOf(number);
		if (!shapes)
			return Failed;
		std::size_t heightGroups = 0;
		if (heights && !GroupsOf(*heights, heightGroups))
			return Fail("a group that's no group");
		const ByGroup byHeight = heights ? Sorted(*heights, heightGroups) : ByGroup();
		std::vector<Records> parts(shapes->size());
		ForEach(budget, shapes->size(), 64, [&](std::size_t g) {
			const Shape& shape = (*shapes)[g];
			auto& part = parts[g];
			const bool lined = g < heightGroups && byHeight.first[g] != byHeight.first[g + 1];
			auto heightOf = [&](double x, double y) { return lined ? HeightAt(*heights, byHeight, g, x, y) : 0.0; };
			for (std::size_t r = 0; r < shape.paths.size(); ++r)
			{
				const Path64& path = shape.paths[r];
				for (std::size_t i = 0; i < path.size(); ++i)
				{
					const double ax = shape.X(path[i]), ay = shape.Y(path[i]);
					if (corners)
					{
						part.insert(part.end(), {static_cast<double>(g), static_cast<double>(r), ax, ay});
						continue;
					}
					const Point64& next = path[(i + 1) % path.size()];
					const double bx = shape.X(next), by = shape.Y(next);
					const double pieces = PiecesIn(ax, ay, bx, by, longest, !heights, heightOf, budget);
					if (!budget.TakeForStep(static_cast<std::uint64_t>(pieces) * 48))
						return;
					for (double j = 0.0; j < pieces; ++j)
					{
						const double t0 = j / pieces, t1 = (j + 1.0) / pieces;
						part.insert(part.end(), {static_cast<double>(g), ax + (bx - ax) * t0, ay + (by - ay) * t0, ax + (bx - ax) * t1, ay + (by - ay) * t1});
					}
				}
			}
		});
		return Gather(parts, corners ? 4 : 5, out);
	}

	// Lines, group ax ay bx by, less what's in their group's shape, or only that. off: how far to their right it's looked at
	// A sixth field in out is the line each is from
	std::uint32_t Run::Sides(const List& lines, double number, double off, List& out, bool inside)
	{
		const Shapes* shapes = ShapesOf(number);
		if (!shapes)
			return Failed;
		if (!(std::abs(off) < MostAcross))
			return Fail("too far off");
		const std::uint32_t wide = out.stride > 5 ? 6 : 5;
		std::vector<Records> parts(lines.count);
		ForEach(budget, lines.count, 256, [&](std::size_t i) {
			const double* line = lines.At(static_cast<std::uint32_t>(i));
			auto put = [&](double t0, double t1) {
				auto& part = parts[i];
				part.insert(part.end(), {line[0], line[1] + (line[3] - line[1]) * t0, line[2] + (line[4] - line[2]) * t0, line[1] + (line[3] - line[1]) * t1,
					line[2] + (line[4] - line[2]) * t1});
				if (wide > 5)
					part.push_back(static_cast<double>(i) + 1.0);
			};
			for (int k = 1; k < 5; ++k)
			{
				if (!(std::abs(line[k]) < MostPlace))
					return;
			}
			std::size_t group;
			if (!Index(line[0], 0.0, shapes->size(), group) || (*shapes)[group].Empty())
			{
				if (!inside)
					put(0.0, 1.0);
				return;
			}
			const Shape& shape = (*shapes)[group];
			const double ax = line[1] * Fine - static_cast<double>(shape.at.x), ay = line[2] * Fine - static_cast<double>(shape.at.y);
			const double dx = (line[3] - line[1]) * Fine, dy = (line[4] - line[2]) * Fine, length2 = dx * dx + dy * dy, length = std::sqrt(length2);
			if (length < 1.0)
				return;

			// where it can go in or out
			std::vector<double> stops = {0.0, 1.0};
			for (const Path64& path : shape.paths)
			{
				for (std::size_t j = 0; j < path.size(); ++j)
				{
					const Point64 &u = path[j], &v = path[(j + 1) % path.size()];
					const double ex = static_cast<double>(v.x - u.x), ey = static_cast<double>(v.y - u.y), det = dx * ey - dy * ex;
					const double wx = static_cast<double>(u.x) - ax, wy = static_cast<double>(u.y) - ay;
					if (std::abs(det) < 1e-4 * std::sqrt(length2 * (ex * ex + ey * ey)) + 1e-9)
					{
						// along it: where the edge's ends are
						for (const Point64* end : {&u, &v})
						{
							const double t = ((static_cast<double>(end->x) - ax) * dx + (static_cast<double>(end->y) - ay) * dy) / length2;
							if (t > 0.0 && t < 1.0)
								stops.push_back(t);
						}
						continue;
					}
					const double t = (wx * ey - wy * ex) / det, on = (wx * dy - wy * dx) / det;
					if (t > 0.0 && t < 1.0 && on > -1e-6 && on < 1.0 + 1e-6)
						stops.push_back(t);
				}
			}
			std::sort(stops.begin(), stops.end());

			double from = -1.0, last = 0.0;
			auto end = [&](double to) {
				if (from >= 0.0 && (to - from) * length > 0.5 * Fine)
					put(from, to);
				from = -1.0;
			};
			for (std::size_t j = 1; j < stops.size(); ++j)
			{
				if (stops[j] - stops[j - 1] < 1e-9)
					continue;
				const double middle = (stops[j] + stops[j - 1]) * 0.5;
				const Point64 at(static_cast<std::int64_t>(ax + dx * middle + dy / length * off * Fine), static_cast<std::int64_t>(ay + dy * middle - dx / length * off * Fine));
				bool in = false;
				for (const Path64& path : shape.paths)
					in ^= PointInPolygon(at, path) == PointInPolygonResult::IsInside;
				if (in == inside && from < 0.0)
					from = stops[j - 1];
				else if (in != inside)
					end(last);
				last = stops[j];
			}
			end(1.0);
		});
		return Gather(parts, wide, out);
	}

	// points: group x y z u v, triangles: a b c surface, clockwise from above. No outside edge
	// that isn't straight longer than longest
	// heights: lines the points are as high as. inner: group x y, put in where the surface would be off without
	std::uint32_t Run::Triangles(double number, double longest, List& points, List& triangles, const List* heights, const List* inner)
	{
		const Shapes* shapes = ShapesOf(number);
		if (!shapes)
			return Failed;
		std::size_t heightGroups = 0, innerGroups = 0;
		if ((heights && !GroupsOf(*heights, heightGroups)) || (inner && !GroupsOf(*inner, innerGroups)))
			return Fail("a group that's no group");
		const ByGroup byHeight = heights ? Sorted(*heights, heightGroups) : ByGroup(), byInner = inner ? Sorted(*inner, innerGroups) : ByGroup();
		const bool split = longest > 8.0 && longest < MostPlace;

		struct Part
		{
			Records points, triangles;
		};
		std::vector<Part> parts(shapes->size());
		std::atomic<bool> failed{false};
		ForEach(budget, shapes->size(), 16, [&](std::size_t g) {
			const Shape& shape = (*shapes)[g];
			if (shape.Empty())
				return;
			const bool lined = g < heightGroups && byHeight.first[g] != byHeight.first[g + 1];
			auto heightOf = [&](const Point64& p) { return lined ? HeightAt(*heights, byHeight, g, shape.X(p), shape.Y(p)) : 0.0; };
			auto piecesOf = [&](const Point64& u, const Point64& v) {
				return PiecesIn(shape.X(u), shape.Y(u), shape.X(v), shape.Y(v), longest, !heights,
					[&](double x, double y) { return lined ? HeightAt(*heights, byHeight, g, x, y) : 0.0; }, budget);
			};
			recipe::Triangles made;
			bool whole = false;
			// one that only just touches itself comes apart a hair in from its edge
			for (double shave : {0.0, 4.0, 16.0, 64.0})
			{
				made.clear();
				whole = Triangulate(shave > 0.0 ? InflatePaths(shape.paths, -shave, JoinType::Miter, EndType::Polygon) : shape.paths, split ? piecesOf : PiecesOf(), budget, made);
				if (whole || budget.Stopped())
					break;
			}
			if (!whole)
			{
				failed = true;
				return;
			}
			if (!budget.TakeForStep(made.size() * 160))
				return;

			if (lined && g < innerGroups)
			{
				std::map<PointKey, double> known;
				for (const Triangle& t : made)
				{
					if (budget.Stopped())
						return;
					for (const Point64& p : t)
					{
						if (const auto [it, fresh] = known.emplace(KeyOf(p), 0.0); fresh)
							it->second = heightOf(p);
					}
				}
				std::vector<std::pair<Point64, double>> extra;
				for (auto i = byInner.first[g]; i < byInner.first[g + 1] && !budget.Stopped(); ++i)
				{
					const double* p = inner->At(byInner.order[i]);
					if (!(std::abs(p[1]) < MostPlace && std::abs(p[2]) < MostPlace))
						continue;
					const Point64 at = Snap(p[1], p[2], shape.at);
					extra.push_back({at, heightOf(at)});
				}
				AddPoints(made, extra, known, 1.0, budget);
			}

			std::map<PointKey, double> places;
			auto& part = parts[g];
			for (const Triangle& t : made)
			{
				if (budget.Stopped())
					return;
				for (const Point64& p : {t[0], t[2], t[1]})
				{
					const auto [it, fresh] = places.emplace(KeyOf(p), static_cast<double>(places.size()));
					if (fresh)
					{
						const double x = shape.X(p), y = shape.Y(p);
						part.points.insert(part.points.end(), {static_cast<double>(g), x, y, heightOf(p), x, y});
					}
					part.triangles.push_back(it->second);
				}
				part.triangles.push_back(0.0);
			}
		});
		if (budget.Stopped())
			return Fail(budget.Why());
		if (failed)
			return Fail("a shape too tangled to make triangles of");

		std::vector<Records> madePoints, madeTriangles;
		double first = 1.0;
		for (auto& part : parts)
		{
			for (std::size_t i = 0; i < part.triangles.size(); ++i)
			{
				if (i % 4 != 3)
					part.triangles[i] += first;
			}
			first += static_cast<double>(part.points.size() / 6);
			madePoints.push_back(std::move(part.points));
			madeTriangles.push_back(std::move(part.triangles));
		}
		if (Gather(madePoints, 6, points) == Failed)
			return Failed;
		return Gather(madeTriangles, 4, triangles);
	}
}
