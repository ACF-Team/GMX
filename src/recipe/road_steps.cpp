#include "recipe/parallel.h"
#include "recipe/steps.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <tuple>

namespace gmx::recipe
{
	using namespace Clipper2Lib;
	using curvegeometry::Row;

	// node road d x y z: points that two roads or more have in common, or that one comes back to. Those further apart in
	// height than apart are nodes of their own
	std::uint32_t Run::Meets(List& out, double apart)
	{
		struct Place
		{
			std::uint64_t key;
			std::uint32_t road;
			double distance;
			DVector position;
		};
		std::vector<Place> places;
		for (std::uint32_t r = 0; r < roads.Count(); ++r)
		{
			for (const Row& row : roads[r].rows)
			{
				const auto x = static_cast<std::uint32_t>(std::llround(row.position.x)), y = static_cast<std::uint32_t>(std::llround(row.position.y));
				places.push_back({(static_cast<std::uint64_t>(x) << 32) | y, r, row.flDistance, row.position});
			}
		}
		ParallelSort(budget, places, [](const Place& a, const Place& b) {
			if (a.key != b.key)
				return a.key < b.key;
			if (a.position.z != b.position.z)
				return a.position.z < b.position.z;
			return a.road != b.road ? a.road < b.road : a.distance < b.distance;
		});

		/// Where each node starts and ends in places
		std::vector<std::pair<std::size_t, std::size_t>> nodes;
		auto finish = [&](std::size_t first, std::size_t last) {
			for (std::size_t i = first + 1; i < last; ++i)
			{
				// one that comes back, not the next bend
				if (places[i].road != places[first].road || std::abs(places[i].distance - places[first].distance) > 256.0)
				{
					nodes.push_back({first, last});
					return;
				}
			}
		};
		std::size_t first = 0;
		for (std::size_t i = 1; i <= places.size(); ++i)
		{
			if (i < places.size() && places[i].key == places[i - 1].key && !(places[i].position.z - places[i - 1].position.z > apart))
				continue;
			finish(first, i);
			first = i;
		}
		std::sort(nodes.begin(), nodes.end(), [&](const auto& a, const auto& b) {
			const Place &p = places[a.first], &q = places[b.first];
			return p.road != q.road ? p.road < q.road : p.distance != q.distance ? p.distance < q.distance : a.first < b.first;
		});

		out.count = 0;
		for (std::size_t n = 0; n < nodes.size(); ++n)
		{
			for (std::size_t i = nodes[n].first; i < nodes[n].second; ++i)
			{
				double* record = lists.Add(out);
				if (!record)
					return Fail("out of memory");
				const Place& p = places[i];
				const std::array values = {static_cast<double>(n) + 1.0, static_cast<double>(p.road) + 1.0, p.distance, p.position.x, p.position.y, p.position.z};
				std::copy(values.begin(), values.end(), record);
			}
		}
		return static_cast<std::uint32_t>(nodes.size());
	}

	// group road from to: stretches of roads within reach of a group's shape
	std::uint32_t Run::Near(double number, double reach, List& out)
	{
		const Shapes* shapes = ShapesOf(number);
		if (!shapes)
			return Failed;
		if (!(reach >= 0.0 && reach <= 8192.0))
			return Fail("reaches too far");
		std::vector<Records> parts(shapes->size());
		ForEach(budget, shapes->size(), 16, [&](std::size_t g) {
			const Shape& shape = (*shapes)[g];
			if (shape.Empty())
				return;
			// a road, and from where to where along it
			std::vector<std::tuple<std::uint32_t, double, double>> found;
			auto look = [&](double x0, double y0, double x1, double y1) {
				const std::size_t before = found.size();
				roads.ForEachNear(x0 - reach, y0 - reach, x1 + reach, y1 + reach, [&](std::uint32_t r, std::uint32_t row) {
					// only what's near of a long stretch
					const Road& road = roads[r];
					const Row &a = road.rows[row], &b = road.rows[row + 1];
					const double wide = road.Across() * std::max(a.flRadius, b.flRadius) + reach;
					double t0 = 0.0, t1 = 1.0;
					auto clip = [&](double at, double way, double low, double high) {
						if (std::abs(way) < 1e-6)
							return;
						const double u = (low - at) / way, v = (high - at) / way;
						t0 = std::max(t0, std::min(u, v));
						t1 = std::min(t1, std::max(u, v));
					};
					clip(a.position.x, b.position.x - a.position.x, x0 - wide, x1 + wide);
					clip(a.position.y, b.position.y - a.position.y, y0 - wide, y1 + wide);
					if (t0 <= t1)
						found.push_back({r, a.flDistance + (b.flDistance - a.flDistance) * t0, a.flDistance + (b.flDistance - a.flDistance) * t1});
				});
				return budget.TakeForStep((found.size() - before) * 64);
			};
			const Rect64 bounds = GetBounds(shape.paths);
			const double x0 = shape.X({bounds.left, bounds.top}), y0 = shape.Y({bounds.left, bounds.top});
			const double x1 = shape.X({bounds.right, bounds.bottom}), y1 = shape.Y({bounds.right, bounds.bottom});
			if (std::max(x1 - x0, y1 - y0) < Roads::Cell * 1.5)
				look(x0, y0, x1, y1);
			else
			{
				// a long one along its outline: its box is mostly empty
				for (const Path64& path : shape.paths)
				{
					for (std::size_t j = 0; j < path.size(); ++j)
					{
						const Point64& next = path[(j + 1) % path.size()];
						const double px = shape.X(path[j]), py = shape.Y(path[j]), dx = shape.X(next) - px, dy = shape.Y(next) - py;
						const double pieces = std::max(1.0, std::ceil(std::max(std::abs(dx), std::abs(dy)) / 512.0));
						for (double i = 0.0; i < pieces; ++i)
						{
							const double ax = px + dx * i / pieces, ay = py + dy * i / pieces, bx = px + dx * (i + 1.0) / pieces, by = py + dy * (i + 1.0) / pieces;
							if (!look(std::min(ax, bx), std::min(ay, by), std::max(ax, bx), std::max(ay, by)))
								return;
						}
					}
				}
			}
			std::sort(found.begin(), found.end());
			auto& part = parts[g];
			for (std::size_t i = 0; i < found.size(); ++i)
			{
				const auto [r, from, to] = found[i];
				if (i && std::get<0>(found[i - 1]) == r && from <= part.back() + 1e-3)
					part.back() = std::max(part.back(), to);
				else
					part.insert(part.end(), {static_cast<double>(g), static_cast<double>(r) + 1.0, from, to});
			}
		});
		return Gather(parts, 4, out);
	}

	// road x y d across z: the nearest place on a road, between the distances in d and across. They, and z, are what's found
	std::uint32_t Run::Along(List& list)
	{
		for (std::uint32_t i = 0; i < list.count; ++i)
		{
			if (!RoadOf(list.At(i)[0]))
				return Failed;
		}
		ForEach(budget, list.count, 256, [&](std::size_t i) {
			double* record = list.At(static_cast<std::uint32_t>(i));
			const auto found = Roads::Nearest(roads[static_cast<std::size_t>(record[0]) - 1], record[1], record[2], record[3], record[4]);
			record[3] = found.distance, record[4] = found.across, record[5] = found.height;
		});
		return list.count;
	}

	// road d x y z wx wy: the middle of its deck at a distance, and the way it goes there
	std::uint32_t Run::Rows(List& list)
	{
		for (std::uint32_t i = 0; i < list.count; ++i)
		{
			if (!RoadOf(list.At(i)[0]))
				return Failed;
		}
		ForEach(budget, list.count, 256, [&](std::size_t i) {
			double* record = list.At(static_cast<std::uint32_t>(i));
			const Road& road = roads[static_cast<std::size_t>(record[0]) - 1];
			const Row row = road.At(record[1]);
			const DVector p = Road::DeckPoint(road, row, (road.deck0 + road.deck1) * 0.5);
			const double level = std::max(std::hypot(row.tangent.x, row.tangent.y), 1e-9);
			record[2] = p.x, record[3] = p.y, record[4] = p.z;
			record[5] = row.tangent.x / level, record[6] = row.tangent.y / level;
		});
		return list.count;
	}

	// in: group road from to. out, five fields: group from to low high, where along its road each group's shape is, a record
	// a stretch, and how far across it reaches there
	std::uint32_t Run::Lengths(double number, const List& in, List& out)
	{
		const Shapes* shapes = ShapesOf(number);
		if (!shapes)
			return Failed;
		for (std::uint32_t i = 0; i < in.count; ++i)
		{
			if (!RoadOf(in.At(i)[1]))
				return Failed;
		}
		std::vector<Records> parts(in.count);
		ForEach(budget, in.count, 32, [&](std::size_t i) {
			const double* record = in.At(static_cast<std::uint32_t>(i));
			std::size_t group;
			if (!Index(record[0], 0.0, shapes->size(), group))
				return;
			const Shape& shape = (*shapes)[group];
			const Road& road = roads[static_cast<std::size_t>(record[1]) - 1];
			struct Stretch
			{
				double from, to, low, high;
			};
			std::vector<Stretch> found;
			for (const Path64& path : shape.paths)
			{
				std::vector<recipe::Along> places;
				for (const Point64& p : path)
					places.push_back(Roads::Nearest(road, shape.X(p), shape.Y(p), record[2], record[3]));
				for (std::size_t j = 0; j < path.size(); ++j)
				{
					const std::size_t next = (j + 1) % path.size();
					const auto &a = places[j], &b = places[next];
					const double length = std::hypot(shape.X(path[j]) - shape.X(path[next]), shape.Y(path[j]) - shape.Y(path[next]));
					if (std::abs(a.distance - b.distance) <= length * 1.5 + 64.0)
						found.push_back({std::min(a.distance, b.distance), std::max(a.distance, b.distance), std::min(a.across, b.across), std::max(a.across, b.across)});
					else
					{
						// from one end of a road that comes round to its other
						for (const auto& p : {a, b})
							found.push_back({p.distance, p.distance, p.across, p.across});
					}
				}
			}
			std::sort(found.begin(), found.end(), [](const Stretch& a, const Stretch& b) { return a.from < b.from; });
			for (std::size_t j = 0; j < found.size();)
			{
				Stretch all = found[j];
				for (++j; j < found.size() && found[j].from <= all.to + 1.0; ++j)
				{
					all.to = std::max(all.to, found[j].to);
					all.low = std::min(all.low, found[j].low);
					all.high = std::max(all.high, found[j].high);
				}
				parts[i].insert(parts[i].end(), {record[0], all.from, all.to, all.low, all.high});
			}
		});
		return Gather(parts, 5, out);
	}

	// in: group road from to low high. out: group ax ay az bx by bz half, the strips' middles from bend to bend and half how
	// wide each is
	std::uint32_t Run::Middles(const List& in, List& out)
	{
		for (std::uint32_t i = 0; i < in.count; ++i)
		{
			if (!RoadOf(in.At(i)[1]))
				return Failed;
		}
		std::vector<Records> parts(in.count);
		ForEach(budget, in.count, 64, [&](std::size_t i) {
			const double* strip = in.At(static_cast<std::uint32_t>(i));
			const Road& road = roads[static_cast<std::size_t>(strip[1]) - 1];
			const double from = std::max(strip[2], road.From()), to = std::min(strip[3], road.To()), middle = (strip[4] + strip[5]) * 0.5;
			if (!(to - from > 1e-3))
				return;
			DVector last = Road::DeckPoint(road, road.At(from), middle);
			auto put = [&](const Row& row) {
				const DVector p = Road::DeckPoint(road, row, middle);
				parts[i].insert(parts[i].end(), {strip[0], last.x, last.y, last.z, p.x, p.y, p.z, (strip[5] - strip[4]) * 0.5});
				last = p;
			};
			auto next = std::upper_bound(road.rows.begin(), road.rows.end(), from + 1e-3, [](double d, const Row& row) { return d < row.flDistance; });
			for (; next != road.rows.end() && next->flDistance < to - 1e-3; ++next)
				put(*next);
			put(road.At(to));
		});
		return Gather(parts, 8, out);
	}

	// road section closed plain x0 y0 x1 y1 u0 u1: every road's cross-section, a side of it each. y is from the deck, u along
	// it. plain: in the road's own material
	std::uint32_t Run::Profile(List& out)
	{
		std::vector<Records> parts(roads.Count());
		ForEach(budget, roads.Count(), 64, [&](std::size_t r) {
			const Road& road = roads[r];
			const auto& curve = roads.CurveOf(road);
			const auto sections = curvegeometry::detail::MakeSections(*curve.pSettings, curve.pBevel);
			for (std::size_t n = 0; n < sections.size(); ++n)
			{
				const auto& section = sections[n];
				const auto& points = section.points;
				double u = 0.0;
				for (std::size_t i = 1; i < points.size() + (section.bClosed ? 1 : 0); ++i)
				{
					const auto &p = points[i - 1], &q = points[i % points.size()];
					const double wide = std::hypot(q.x - p.x, q.y - p.y), offset = curve.pSettings->flOffset;
					parts[r].insert(parts[r].end(), {static_cast<double>(r) + 1.0, static_cast<double>(n), section.bClosed ? 1.0 : 0.0,
						section.material.empty() ? 1.0 : 0.0, p.x + offset, p.y - road.deckY, q.x + offset, q.y - road.deckY, u, u + wide});
					u += wide;
				}
			}
		});
		return Gather(parts, 10, out);
	}
}
