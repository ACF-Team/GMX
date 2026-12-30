#include "recipe/build_kit.h"

#include <algorithm>
#include <cmath>
#include <span>

namespace gmx::recipe
{
	namespace
	{
		constexpr double MostPlace = 1e6, MostTexel = 1e9;
		/// A triangle's corners can be anywhere in a square, the widest there are are this
		constexpr double MostCorner = 3e8;
		constexpr std::size_t MostCorners = 4096, MostGroups = 4000000, MostVertices = 4000000;
		/// A liquid's surface, in the world
		constexpr double MostHeight = 1e11;
		constexpr std::size_t MostBodies = 1000000;

		template <class P>
		double Turn(const P& a, const P& b, const P& c)
		{
			return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
		}
	}

	std::uint32_t BuildKit::DoStep(int step, const double*, List* const* l)
	{
		switch (static_cast<Step>(step))
		{
		case Step::Edges: return Edges(*l[0], *l[1]);
		case Step::Offset: return Offset(*l[0], *l[1], *l[2]);
		case Step::Rectangles: return Rectangles(*l[0], *l[1]);
		case Step::Lowest: return Lowest(*l[0], *l[1], *l[2]);
		case Step::Under: return Under(*l[0], *l[1], *l[2], *l[3]);
		case Step::Faces: return Faces(*l[0], *l[1]);
		case Step::Smooth: return Smooth(*l[0], *l[1]);
		case Step::Mesh: return Mesh(*l[0], *l[1]);
		case Step::LiquidAreas: return LiquidAreas(*l[0], *l[1], *l[2]);
		case Step::LiquidSurface: return LiquidSurfaceOf(*l[0], *l[1]);
		case Step::LiquidDrops: return LiquidDrops(*l[0], *l[1]);
		}
		return Fail("no such step");
	}

	bool BuildKit::OutlinesOf(const List& corners, std::vector<Point>& points, std::vector<Outline>& outlines)
	{
		points.clear();
		outlines.clear();
		for (std::uint32_t i = 0; i < corners.count; ++i)
		{
			const double* corner = corners.At(i);
			std::size_t group;
			if (!Index(corner[0], 0.0, MostGroups, group) || !(std::abs(corner[1]) < MostPlace && std::abs(corner[2]) < MostPlace))
			{
				Fail("a corner of no group, or too far off");
				return false;
			}
			if (outlines.empty() || outlines.back().group != corner[0])
				outlines.push_back({corner[0], i, 0});
			if (++outlines.back().count > MostCorners)
			{
				Fail("an outline with too many corners");
				return false;
			}
			points.push_back({corner[1], corner[2]});
		}
		return true;
	}

	bool BuildKit::PlanesOf(const List& in, Planes& planes)
	{
		std::size_t groups = 0, group;
		for (std::uint32_t i = 0; i < in.count; ++i)
		{
			const double* plane = in.At(i);
			if (!Index(plane[0], 0.0, MostGroups, group) || !(std::abs(plane[1]) < MostPlace && std::abs(plane[2]) < MostPlace && std::abs(plane[3]) < 1e12))
			{
				Fail("a plane of no group, or that can't be");
				return false;
			}
			groups = std::max(groups, group + 1);
		}
		planes.first.assign(groups + 1, 0);
		for (std::uint32_t i = 0; i < in.count; ++i)
			++planes.first[static_cast<std::size_t>(in.At(i)[0]) + 1];
		for (std::size_t g = 0; g < groups; ++g)
		{
			if (planes.first[g + 1] > 32)
			{
				Fail("too many planes in a group");
				return false;
			}
			planes.first[g + 1] += planes.first[g];
		}
		left_.assign(planes.first.begin(), planes.first.end());
		planes.all.resize(in.count);
		for (std::uint32_t i = 0; i < in.count; ++i)
		{
			const double* plane = in.At(i);
			planes.all[left_[static_cast<std::size_t>(plane[0])]++] = {plane[1], plane[2], plane[3]};
		}
		return true;
	}

	std::span<const BuildKit::Plane> BuildKit::Planes::Of(double group) const
	{
		const auto g = static_cast<std::size_t>(group);
		if (g + 1 >= first.size())
			return {};
		return std::span(all).subspan(first[g], first[g + 1] - first[g]);
	}

	double* BuildKit::Add(List& list)
	{
		double* record = lists.Add(list);
		if (!record)
			Fail("out of memory");
		return record;
	}

	// corners: group x y. out: group ax ay bx by nx ny length index, an outline's sides with the way out of each
	std::uint32_t BuildKit::Edges(const List& corners, List& out)
	{
		if (!OutlinesOf(corners, points_, outlines_))
			return Failed;
		out.count = 0;
		for (const Outline& o : outlines_)
		{
			for (std::uint32_t i = 0; i < o.count; ++i)
			{
				const Point &p = points_[o.first + i], &q = points_[o.first + (i + 1 < o.count ? i + 1 : 0)];
				const double dx = q.x - p.x, dy = q.y - p.y, length = std::sqrt(dx * dx + dy * dy), by = 1.0 / std::max(length, 0.001);
				double* e = Add(out);
				if (!e)
					return Failed;
				const double values[] = {o.group, p.x, p.y, q.x, q.y, dy * by, -dx * by, length, i + 1.0};
				std::fill(std::copy(std::begin(values), std::end(values), e), e + out.stride, 0.0);
			}
		}
		return out.count;
	}

	// corners: group x y. by: one a group, the first group's first: how far out, or in. out: group x y
	std::uint32_t BuildKit::Offset(const List& corners, const List& by, List& out)
	{
		if (!OutlinesOf(corners, points_, outlines_))
			return Failed;
		out.count = 0;
		if (!lists.Need(out, corners.count))
			return Fail("out of memory");
		for (const Outline& o : outlines_)
		{
			std::size_t group;
			const double distance = Index(o.group, 1.0, by.count, group) ? by.At(static_cast<std::uint32_t>(group))[0] : 0.0;
			if (!(std::abs(distance) < MostPlace))
				return Fail("an outline moved too far");
			const auto normal = [&](std::uint32_t i, std::uint32_t j) {
				const Point &p = points_[o.first + i], &q = points_[o.first + j];
				const double dx = q.x - p.x, dy = q.y - p.y, length = std::max(std::sqrt(dx * dx + dy * dy), 0.001);
				return Point{dy / length, -dx / length};
			};
			Point was = normal(o.count - 1, 0);
			for (std::uint32_t i = 0; i < o.count; ++i)
			{
				const Point is = normal(i, i + 1 < o.count ? i + 1 : 0), &p = points_[o.first + i];
				const double scale = distance / std::max(1.0 + was.x * is.x + was.y * is.y, 0.35);
				double* corner = out.At(out.count++);
				corner[0] = o.group;
				corner[1] = p.x + (was.x + is.x) * scale;
				corner[2] = p.y + (was.y + is.y) * scale;
				std::fill(corner + 3, corner + out.stride, 0.0);
				was = is;
			}
		}
		return out.count;
	}

	// corners: group x y. out: group x y ax ay halflong halfshort area. The smallest rectangle round each outline: its middle, the way
	// its long side goes and half its sides, and what the outline itself covers
	std::uint32_t BuildKit::Rectangles(const List& corners, List& out)
	{
		if (!OutlinesOf(corners, points_, outlines_))
			return Failed;
		out.count = 0;
		for (const Outline& o : outlines_)
		{
			const Point* p = points_.data() + o.first;
			double best = 1e30, middleX = 0.0, middleY = 0.0, alongX = 1.0, alongY = 0.0, halfLong = 0.0, halfShort = 0.0, area = 0.0;
			for (std::uint32_t i = 0; i < o.count; ++i)
			{
				if (budget.Stopped())
					return Fail(budget.Why());
				const Point &a = p[i], &b = p[i + 1 < o.count ? i + 1 : 0];
				area += ((a.x - p[0].x) * (b.y - p[0].y) - (b.x - p[0].x) * (a.y - p[0].y)) * 0.5;
				double dx = b.x - a.x, dy = b.y - a.y;
				const double length = std::sqrt(dx * dx + dy * dy);
				if (length < 1.0)
					continue;
				dx /= length;
				dy /= length;
				double low0 = 1e30, low1 = 1e30, high0 = -1e30, high1 = -1e30;
				for (std::uint32_t j = 0; j < o.count; ++j)
				{
					const double s = p[j].x * dx + p[j].y * dy, t = p[j].y * dx - p[j].x * dy;
					low0 = std::min(low0, s);
					high0 = std::max(high0, s);
					low1 = std::min(low1, t);
					high1 = std::max(high1, t);
				}
				const double wide = high0 - low0, deep = high1 - low1;
				if (wide * deep >= best)
					continue;
				best = wide * deep;
				const double s = (low0 + high0) * 0.5, t = (low1 + high1) * 0.5;
				middleX = s * dx - t * dy;
				middleY = s * dy + t * dx;
				alongX = wide >= deep ? dx : -dy;
				alongY = wide >= deep ? dy : dx;
				halfLong = std::max(wide, deep) * 0.5;
				halfShort = std::min(wide, deep) * 0.5;
			}
			double* r = Add(out);
			if (!r)
				return Failed;
			const double values[] = {o.group, middleX, middleY, alongX, alongY, halfLong, halfShort, area};
			std::fill(std::copy(std::begin(values), std::end(values), r), r + out.stride, 0.0);
		}
		return out.count;
	}

	// corners: group x y. planes: group x y c. out: group x y height px py last, convex pieces of each outline, a corner each:
	// where each of its group's planes is the lowest, with how high that is and its x and y. Triangles without planes.
	// last: 1 for a piece's last corner
	std::uint32_t BuildKit::Lowest(const List& corners, const List& planes, List& out)
	{
		if (!OutlinesOf(corners, points_, outlines_) || !PlanesOf(planes, planes_))
			return Failed;
		out.count = 0;
		bool full = false;
		for (const Outline& o : outlines_)
		{
			const auto lowest = planes_.Of(o.group);
			const auto put = [&](const Point* at, std::size_t count, const Plane& plane) {
				for (std::size_t i = 0; i < count; ++i)
				{
					double* corner = lists.Add(out);
					if (!corner)
					{
						full = true;
						return;
					}
					const double values[] = {o.group, at[i].x, at[i].y, plane.At(at[i]), plane.x, plane.y, i + 1 == count ? 1.0 : 0.0};
					std::fill(std::copy(std::begin(values), std::end(values), corner), corner + out.stride, 0.0);
				}
			};
			const auto triangle = [&](const Point& a, const Point& b, const Point& c) {
				if (lowest.empty())
				{
					const Point whole[3] = {a, b, c};
					put(whole, 3, {0.0, 0.0, 0.0});
					return;
				}
				for (std::size_t k = 0; k < lowest.size(); ++k)
				{
					// each plane cuts off a corner at most, so it stays convex and grows by one
					Point one[40] = {a, b, c}, two[40];
					Point *from = one, *to = two;
					std::size_t count = 3;
					for (std::size_t other = 0; other < lowest.size() && count >= 3; ++other)
					{
						if (other == k)
							continue;
						const auto over = [&](const Point& p) { return lowest[other].At(p) - lowest[k].At(p); };
						std::size_t kept = 0;
						double u = over(from[0]);
						for (std::size_t i = 0; i < count && kept + 2 < std::size(one); ++i)
						{
							const Point &p = from[i], &q = from[i + 1 < count ? i + 1 : 0];
							const double v = over(q);
							if (u >= 0.0)
								to[kept++] = p;
							if ((u > 0.0 && v < 0.0) || (u < 0.0 && v > 0.0))
								to[kept++] = {p.x + (q.x - p.x) * u / (u - v), p.y + (q.y - p.y) * u / (u - v)};
							u = v;
						}
						std::swap(from, to);
						count = kept;
					}
					if (count < 3 || count > 12)
						continue;
					double area = 0.0;
					for (std::size_t i = 0; i < count; ++i)
						area += from[i].x * from[i + 1 < count ? i + 1 : 0].y - from[i + 1 < count ? i + 1 : 0].x * from[i].y;
					if (std::abs(area) >= 2.0)
						put(from, count, lowest[k]);
				}
			};

			if (o.count < 3)
				continue;
			const Point* p = points_.data() + o.first;
			left_.resize(o.count);
			for (std::uint32_t i = 0; i < o.count; ++i)
				left_[i] = i;
			while (left_.size() > 3)
			{
				if (budget.Stopped())
					return Fail(budget.Why());
				const std::size_t n = left_.size();
				std::size_t ear = n;
				for (std::size_t i = 0; i < n && ear == n; ++i)
				{
					const std::size_t before = i ? i - 1 : n - 1, after = i + 1 < n ? i + 1 : 0;
					const Point &a = p[left_[before]], &b = p[left_[i]], &c = p[left_[after]];
					if (Turn(a, b, c) <= 0.0)
						continue;
					bool clear = true;
					for (std::size_t k = 0; k < n && clear; ++k)
					{
						if (k == i || k == before || k == after)
							continue;
						const Point& q = p[left_[k]];
						const auto on = [&](const Point& r) { return q.x == r.x && q.y == r.y; };
						// one on the side it's cut along is in the way too
						clear = on(a) || on(b) || on(c) || !(Turn(a, b, q) >= 0.0 && Turn(b, c, q) >= 0.0 && Turn(c, a, q) >= 0.0);
					}
					if (clear)
					{
						ear = i;
						triangle(a, b, c);
					}
				}
				if (ear == n)
				{
					// a corner that's no corner, or an outline that crosses itself: it goes without a triangle
					double least = 1e300;
					for (std::size_t i = 0; i < n; ++i)
					{
						const double size = std::abs(Turn(p[left_[i ? i - 1 : n - 1]], p[left_[i]], p[left_[i + 1 < n ? i + 1 : 0]]));
						if (size < least)
						{
							least = size;
							ear = i;
						}
					}
				}
				left_.erase(left_.begin() + static_cast<std::ptrdiff_t>(ear));
			}
			triangle(p[left_[0]], p[left_[1]], p[left_[2]]);
			if (full)
				return Fail("out of memory");
		}
		return out.count;
	}

	// corners, beside: group x y, the same outlines and another of each. planes: group x y c
	// out: group ax ay ah bx by bh cx cy ch dx dy dh nx ny. The outlines' sides cut where the lowest plane over them
	// changes, from a to b, with the same stretch of the other from d to c, how high the planes are there, and the way out
	std::uint32_t BuildKit::Under(const List& corners, const List& beside, const List& planes, List& out)
	{
		if (!OutlinesOf(corners, points_, outlines_) || !OutlinesOf(beside, others_, otherOutlines_) || !PlanesOf(planes, planes_))
			return Failed;
		if (points_.size() != others_.size() || outlines_.size() != otherOutlines_.size())
			return Fail("outlines that don't go together");
		out.count = 0;
		std::vector<double> stops;
		for (std::size_t n = 0; n < outlines_.size(); ++n)
		{
			const Outline& o = outlines_[n];
			if (otherOutlines_[n].count != o.count)
				return Fail("outlines that don't go together");
			const auto lowest = planes_.Of(o.group);
			if (lowest.empty())
				continue;
			const auto height = [&](const Point& p) {
				double least = 1e30;
				for (const Plane& plane : lowest)
					least = std::min(least, plane.At(p));
				return least;
			};
			for (std::uint32_t i = 0; i < o.count; ++i)
			{
				if (budget.Stopped())
					return Fail(budget.Why());
				const std::uint32_t j = i + 1 < o.count ? i + 1 : 0;
				const Point &p = points_[o.first + i], &q = points_[o.first + j], &s = others_[o.first + i], &r = others_[o.first + j];
				const double dx = q.x - p.x, dy = q.y - p.y, length = std::sqrt(dx * dx + dy * dy);
				if (length < 0.5)
					continue;
				stops.assign({0.0, 1.0});
				for (std::size_t a = 0; a < lowest.size(); ++a)
				{
					for (std::size_t b = a + 1; b < lowest.size(); ++b)
					{
						const double from = lowest[a].At(p) - lowest[b].At(p), to = lowest[a].At(q) - lowest[b].At(q);
						if ((from > 0.01 && to < -0.01) || (from < -0.01 && to > 0.01))
							stops.push_back(from / (from - to));
					}
				}
				std::sort(stops.begin(), stops.end());
				for (std::size_t k = 0; k + 1 < stops.size(); ++k)
				{
					if (stops[k + 1] - stops[k] < 0.001)
						continue;
					const auto between = [](const Point& u, const Point& v, double t) { return Point{u.x + (v.x - u.x) * t, u.y + (v.y - u.y) * t}; };
					const Point a = between(p, q, stops[k]), b = between(p, q, stops[k + 1]), c = between(s, r, stops[k + 1]), d = between(s, r, stops[k]);
					double* e = Add(out);
					if (!e)
						return Failed;
					const double values[] = {o.group, a.x, a.y, height(a), b.x, b.y, height(b), c.x, c.y, height(c), d.x, d.y, height(d), dy / length, -dx / length};
					std::fill(std::copy(std::begin(values), std::end(values), e), e + out.stride, 0.0);
				}
			}
		}
		return out.count;
	}

	namespace
	{
		/// Whether they're all nearer 0 than most
		inline bool Within(double a, double b, double c, double most)
		{
			return (std::abs(a) < most) & (std::abs(b) < most) & (std::abs(c) < most);
		}
	}

	// place: x y z. texel: u v colour
	bool BuildKit::VertexOf(const double* place, std::uint32_t normal, const double* texel, gmxsweep::Vertex& vertex)
	{
		const double colour = texel[2];
		if (!Within(place[0], place[1], place[2], MostCorner) || !Within(texel[0], texel[1], 0.0, MostTexel) || !(colour >= 0.0 && colour <= 4294967295.0))
		{
			Fail("a corner too far off, or no such colour");
			return false;
		}
		vertex = {{static_cast<float>(place[0]), static_cast<float>(place[1]), static_cast<float>(place[2])}, normal, {static_cast<float>(texel[0]), static_cast<float>(texel[1])},
			static_cast<std::uint32_t>(colour)};
		return true;
	}

	bool BuildKit::NormalOf(const double* normal, std::uint32_t& packed)
	{
		if (!Within(normal[0], normal[1], normal[2], 2.0))
		{
			Fail("no such direction");
			return false;
		}
		packed = gmxmap::PackNormal(static_cast<float>(normal[0]), static_cast<float>(normal[1]), static_cast<float>(normal[2]));
		return true;
	}

	// faces: material solid nx ny nz count, flat and convex. corners: x y z u v colour, count a face in turn, either way round:
	// it faces the way of its normal. A material of -1 is none
	std::uint32_t BuildKit::Faces(const List& faces, const List& corners)
	{
		if (!mesh)
			return surface ? 0 : Fail("triangles are made for a square, in Build");
		auto& vertices = mesh->vertices;
		const std::size_t had = vertices.size();
		if (had + corners.count > MostVertices)
			return Fail("too many triangles");
		vertices.resize(had + corners.count);
		gmxsweep::Vertex* to = vertices.data() + had;
		auto base = static_cast<std::uint32_t>(had);
		std::uint32_t first = 0;
		// what the last face went in
		double partMaterial = -1.0, partSolid = 0.0;
		std::vector<std::uint32_t>* indices = nullptr;
		for (std::uint32_t f = 0; f < faces.count; ++f)
		{
			const double* face = faces.At(f);
			std::size_t material, count;
			if (!Index(face[5], 3.0, 253, count) || first + (count += 3) > corners.count)
				return Fail("a face without its corners");
			const std::uint32_t at = first;
			first += static_cast<std::uint32_t>(count);
			if (face[0] == -1.0)
				continue;
			if (!indices || face[0] != partMaterial || face[1] != partSolid)
			{
				if (!Index(face[0], 0.0, materials_, material))
					return Fail("no such material");
				partMaterial = face[0];
				partSolid = face[1];
				indices = &gmxsweep::detail::PartOf(*mesh, static_cast<std::uint32_t>(material), solid && face[1] != 0.0).indices;
			}
			std::uint32_t normal;
			if (!NormalOf(face + 2, normal))
				return Failed;
			for (std::uint32_t c = 0; c < count; ++c)
			{
				const double* corner = corners.At(at + c);
				if (!VertexOf(corner, normal, corner + 3, *to++))
					return Failed;
			}
			// by all of it: its first corners can be in a line
			double facing = 0.0;
			const double* a = corners.At(at);
			for (std::uint32_t k = 1; k + 1 < count; ++k)
			{
				const double *b = corners.At(at + k), *c = corners.At(at + k + 1);
				const double u[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, v[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
				facing += (u[1] * v[2] - u[2] * v[1]) * face[2] + (u[2] * v[0] - u[0] * v[2]) * face[3] + (u[0] * v[1] - u[1] * v[0]) * face[4];
			}
			// clockwise from the front: from its first corner on, or from its last back
			const auto last = static_cast<std::uint32_t>(count) - 1;
			const std::uint32_t start = facing > 0.0 ? base + last : base, way = facing > 0.0 ? ~0u : 1u;
			const std::size_t was = indices->size();
			indices->resize(was + (count - 2) * 3);
			std::uint32_t* index = indices->data() + was;
			for (std::uint32_t k = 1; k < last; ++k)
			{
				*index++ = start;
				*index++ = start + way * k;
				*index++ = start + way * (k + 1);
			}
			base += static_cast<std::uint32_t>(count);
		}
		vertices.resize(base);
		return first == corners.count ? faces.count : Fail("corners of no face");
	}

	// vertices: x y z nx ny nz u v colour place group smooth, their directions set from the triangles they're in. Those of the
	// same place are shaded as one when they face within smooth of each other, its cosine. A place is a number under the
	// vertices' count or so, and is another one in each group: those of a group come one after another
	std::uint32_t BuildKit::Smooth(List& vertices, const List& triangles)
	{
		const std::uint32_t count = vertices.count;
		directions_.assign(std::size_t{count} * 3, 0.0);
		for (std::uint32_t t = 0; t < triangles.count; ++t)
		{
			const double* triangle = triangles.At(t);
			std::size_t corner[3];
			for (int k = 0; k < 3; ++k)
			{
				if (!Index(triangle[k], 1.0, count, corner[k]))
					return Fail("no such corner");
			}
			const double *a = vertices.At(static_cast<std::uint32_t>(corner[0])), *b = vertices.At(static_cast<std::uint32_t>(corner[1])),
						 *c = vertices.At(static_cast<std::uint32_t>(corner[2]));
			const double e[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]}, f[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
			const double n[3] = {e[1] * f[2] - e[2] * f[1], e[2] * f[0] - e[0] * f[2], e[0] * f[1] - e[1] * f[0]};
			const double length = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
			if (!(length > 1e-9 && length < 1e30))
				continue;
			for (const auto at : corner)
			{
				for (int axis = 0; axis < 3; ++axis)
					directions_[at * 3 + static_cast<std::size_t>(axis)] += n[axis] / length;
			}
		}

		constexpr std::uint32_t None = 0xFFFFFFFFu;
		// by place: the group that was here last and its first facing
		places_.clear();
		facings_.clear();
		left_.assign(count, None);
		std::uint32_t run = 0;
		for (std::uint32_t i = 0; i < count; ++i)
		{
			const double* vertex = vertices.At(i);
			if (i && vertex[10] != vertices.At(i - 1)[10])
				++run;
			std::size_t place;
			if (!Index(vertex[9], 0.0, std::size_t{count} * 4 + 1000000, place))
				return Fail("no such place");
			double* own = &directions_[std::size_t{i} * 3];
			const double length = std::sqrt(own[0] * own[0] + own[1] * own[1] + own[2] * own[2]);
			if (!(length > 1e-9))
				continue;
			for (int axis = 0; axis < 3; ++axis)
				own[axis] /= length;
			if (place >= places_.size())
				places_.resize(place + 1, {None, None});
			auto& here = places_[place];
			if (here.first != run)
				here = {run, None};
			std::uint32_t facing = here.second, last = None;
			while (facing != None && !(facings_[facing].first[0] * own[0] + facings_[facing].first[1] * own[1] + facings_[facing].first[2] * own[2] >= vertex[11]))
			{
				last = facing;
				facing = facings_[facing].next;
			}
			if (facing == None)
			{
				facing = static_cast<std::uint32_t>(facings_.size());
				facings_.push_back({{own[0], own[1], own[2]}, {0.0, 0.0, 0.0}, None});
				(last == None ? here.second : facings_[last].next) = facing;
			}
			for (int axis = 0; axis < 3; ++axis)
				facings_[facing].sum[axis] += own[axis];
			left_[i] = facing;
		}
		for (std::uint32_t i = 0; i < count; ++i)
		{
			double* vertex = vertices.At(i);
			const double none[3] = {0.0, 0.0, 1.0};
			const double* sum = left_[i] == None ? none : facings_[left_[i]].sum;
			const double length = std::max(std::sqrt(sum[0] * sum[0] + sum[1] * sum[1] + sum[2] * sum[2]), 1e-9);
			for (int axis = 0; axis < 3; ++axis)
				vertex[3 + axis] = sum[axis] / length;
		}
		return count;
	}

	// vertices: x y z nx ny nz u v colour. triangles: a b c material solid, clockwise from the front
	std::uint32_t BuildKit::Mesh(const List& vertices, const List& triangles)
	{
		if (!mesh)
			return surface ? 0 : Fail("triangles are made for a square, in Build");
		const auto base = static_cast<std::uint32_t>(mesh->vertices.size());
		if (std::uint64_t{base} + vertices.count > MostVertices)
			return Fail("too many triangles");
		for (std::uint32_t i = 0; i < vertices.count; ++i)
		{
			const double* vertex = vertices.At(i);
			std::uint32_t normal;
			if (!NormalOf(vertex + 3, normal) || !VertexOf(vertex, normal, vertex + 6, mesh->vertices.emplace_back()))
				return Failed;
		}
		gmxsweep::Part* part = nullptr;
		for (std::uint32_t t = 0; t < triangles.count; ++t)
		{
			const double* triangle = triangles.At(t);
			std::size_t corner[3], material;
			for (int k = 0; k < 3; ++k)
			{
				if (!Index(triangle[k], 1.0, vertices.count, corner[k]))
					return Fail("no such corner");
			}
			if (triangle[3] == -1.0)
				continue;
			if (!Index(triangle[3], 0.0, materials_, material))
				return Fail("no such material");
			const bool collides = solid && triangle[4] != 0.0;
			if (!part || part->material != material || part->collides != collides)
				part = &gmxsweep::detail::PartOf(*mesh, static_cast<std::uint32_t>(material), collides);
			for (const auto c : corner)
				part->indices.push_back(base + static_cast<std::uint32_t>(c));
		}
		return triangles.count;
	}

	// bodies: material under contents sea height depth low high flow blend model. rings: body count. corners: x y
	std::uint32_t BuildKit::LiquidAreas(const List& bodies, const List& rings, const List& corners)
	{
		if (!liquids)
			return Fail("liquids are made for the whole map, in Whole");
		if (liquids->bodies.size() + bodies.count > MostBodies || liquids->corners.size() + corners.count > MostVertices)
			return Fail("too much liquid");
		const auto bodyFirst = static_cast<std::uint32_t>(liquids->bodies.size()), cornerFirst = static_cast<std::uint32_t>(liquids->corners.size());
		for (std::uint32_t i = 0; i < bodies.count; ++i)
		{
			const double* b = bodies.At(i);
			std::size_t material, under, contents, sea, model;
			if (!Index(b[0], -1.0, materials_ + 1ull, material) || !Index(b[1], -1.0, materials_ + 1ull, under) || !Index(b[2], 0.0, 1ull << 32, contents) ||
				!Index(b[3], 0.0, 1ull << 31, sea) || !Index(b[10], 0.0, 1ull << 31, model))
				return Fail("a liquid of no material, or that can't be");
			for (int k = 4; k < 10; ++k)
			{
				if (!(std::abs(b[k]) < MostHeight))
					return Fail("a liquid that's too far off");
			}
			liquids->bodies.push_back({static_cast<std::int32_t>(material) - 1, static_cast<std::int32_t>(under) - 1, static_cast<std::uint32_t>(contents), static_cast<std::uint32_t>(sea), b[4],
				b[5], b[6], b[7], b[8], b[9], static_cast<std::uint32_t>(model)});
		}
		std::uint32_t first = 0;
		for (std::uint32_t i = 0; i < rings.count; ++i)
		{
			std::size_t body, count;
			if (!Index(rings.At(i)[0], 1.0, bodies.count, body) || !Index(rings.At(i)[1], 0.0, corners.count - first + 1ull, count))
				return Fail("a ring of no liquid, or with more corners than there are");
			liquids->rings.push_back({bodyFirst + static_cast<std::uint32_t>(body), cornerFirst + first, static_cast<std::uint32_t>(count)});
			first += static_cast<std::uint32_t>(count);
		}
		for (std::uint32_t i = 0; i < corners.count; ++i)
		{
			const double* corner = corners.At(i);
			if (!(std::abs(corner[0]) < MostHeight && std::abs(corner[1]) < MostHeight))
				return Fail("a liquid that's too far off");
			liquids->corners.push_back({corner[0], corner[1]});
		}
		return bodies.count;
	}

	// corners: x y z depth flowx flowy share otherheight. triangles: a b c body other way, either way round. An other of 0 is none
	std::uint32_t BuildKit::LiquidSurfaceOf(const List& corners, const List& triangles)
	{
		if (!surface)
			return mesh ? 0 : Fail("a liquid's surface is made for a square, in Build");
		const auto base = static_cast<std::uint32_t>(surface->corners.size());
		if (std::uint64_t{base} + corners.count > MostVertices || std::uint64_t{surface->triangles.size()} + triangles.count > MostVertices * 2)
			return Fail("too much liquid");
		for (std::uint32_t i = 0; i < corners.count; ++i)
		{
			const double* c = corners.At(i);
			if (!Within(c[0], c[1], c[2], MostCorner) || !(c[3] >= 0.0 && c[3] < MostCorner) || !Within(c[4], c[5], 0.0, 1e6) || !(c[6] >= 0.0 && c[6] <= 1.0) || !(std::abs(c[7]) < MostHeight))
				return Fail("a liquid's corner too far off, or that can't be");
			surface->corners.push_back({static_cast<float>(c[0]), static_cast<float>(c[1]), static_cast<float>(c[2]), static_cast<float>(c[3]), {static_cast<float>(c[4]), static_cast<float>(c[5])},
				static_cast<float>(c[6]), c[7]});
		}
		for (std::uint32_t t = 0; t < triangles.count; ++t)
		{
			const double* triangle = triangles.At(t);
			std::size_t corner[3], body, other, way;
			for (int k = 0; k < 3; ++k)
			{
				if (!Index(triangle[k], 1.0, corners.count, corner[k]))
					return Fail("no such corner");
			}
			if (!Index(triangle[3], 1.0, MostBodies, body) || !Index(triangle[4], 0.0, MostBodies, other) || !Index(triangle[5], 0.0, 3, way))
				return Fail("no such liquid");
			const double *a = corners.At(static_cast<std::uint32_t>(corner[0])), *b = corners.At(static_cast<std::uint32_t>(corner[1])), *c = corners.At(static_cast<std::uint32_t>(corner[2]));
			const double turn = (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]);
			// one that's on its side has no surface
			if (std::abs(turn) < 0.01)
				continue;
			if (turn < 0.0)
				std::swap(corner[1], corner[2]);
			surface->triangles.push_back({{base + static_cast<std::uint32_t>(corner[0]), base + static_cast<std::uint32_t>(corner[1]), base + static_cast<std::uint32_t>(corner[2])},
				static_cast<std::uint32_t>(body), other ? static_cast<std::uint32_t>(other) - 1 : NoLiquid, static_cast<std::uint32_t>(way)});
		}
		return triangles.count;
	}

	// drops: body count. points: x y z wayx wayy width depth speed, count a drop in turn
	std::uint32_t BuildKit::LiquidDrops(const List& drops, const List& points)
	{
		if (!surface)
			return mesh ? 0 : Fail("a liquid's drops are made for a square, in Build");
		if (surface->drops.size() + drops.count > MostVertices || surface->points.size() + points.count > MostVertices)
			return Fail("too much liquid");
		auto first = static_cast<std::uint32_t>(surface->points.size());
		std::uint32_t left = points.count;
		for (std::uint32_t i = 0; i < drops.count; ++i)
		{
			std::size_t body, count;
			if (!Index(drops.At(i)[0], 1.0, MostBodies, body) || !Index(drops.At(i)[1], 2.0, left - 1ull, count) || left < 2)
				return Fail("a drop of no liquid, or with more points than there are");
			count += 2;
			surface->drops.push_back({static_cast<std::uint32_t>(body), first, static_cast<std::uint32_t>(count)});
			first += static_cast<std::uint32_t>(count);
			left -= static_cast<std::uint32_t>(count);
		}
		for (std::uint32_t i = 0; i < points.count; ++i)
		{
			const double* p = points.At(i);
			if (!Within(p[0], p[1], p[2], MostCorner) || !Within(p[3], p[4], 0.0, 1.001) || !(p[5] >= 0.0 && p[5] < MostCorner) || !(p[6] >= 0.0 && p[6] < MostCorner) || !(std::abs(p[7]) < 1e6))
				return Fail("a drop too far off, or that can't be");
			auto& to = surface->points.emplace_back();
			to = {static_cast<float>(p[0]), static_cast<float>(p[1]), static_cast<float>(p[2]), {static_cast<float>(p[3]), static_cast<float>(p[4])}, static_cast<float>(p[5]), static_cast<float>(p[6]),
				static_cast<float>(p[7])};
		}
		return drops.count;
	}
}
