#include "gmx/liquid/join.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <utility>

namespace gmx::liquid
{
	namespace
	{
		/// Surfaces further over each other than this don't run into each other
		constexpr double Reach = 48.0;
		/// Ground nearer to a surface than this has no liquid on it
		constexpr double Shallow = 1.0;
		/// Corners this near are the same one
		constexpr double Same = 0.1;

		struct Edge
		{
			double x, y, z;
			std::size_t part;
			std::uint32_t a, b;
			bool open;
		};

		/// By part and corner, whether it's at an edge no other triangle has, in this square or the next
		std::vector<std::vector<bool>> OpenCorners(const std::vector<Part>& parts, recipe::LiquidSurface Part::*which)
		{
			std::vector<Edge> edges;
			std::vector<std::vector<bool>> open(parts.size());
			for (std::size_t p = 0; p < parts.size(); ++p)
			{
				const auto& made = parts[p].*which;
				open[p].resize(made.corners.size());
				std::map<std::pair<std::uint32_t, std::uint32_t>, int> own;
				for (const auto& triangle : made.triangles)
				{
					for (int k = 0; k < 3; ++k)
						++own[std::minmax(triangle.corners[k], triangle.corners[(k + 1) % 3])];
				}
				for (const auto& [edge, count] : own)
				{
					if (count > 1)
						continue;
					const auto &a = made.corners[edge.first], &b = made.corners[edge.second];
					const auto& corner = parts[p].corner;
					edges.push_back({corner[0] + (double{a.x} + b.x) * 0.5, corner[1] + (double{a.y} + b.y) * 0.5, corner[2] + (double{a.z} + b.z) * 0.5, p, edge.first, edge.second, true});
				}
			}
			std::ranges::sort(edges, {}, &Edge::x);
			for (std::size_t i = 0; i < edges.size(); ++i)
			{
				for (std::size_t j = i + 1; j < edges.size() && edges[j].x - edges[i].x < Same; ++j)
				{
					if (std::abs(edges[j].y - edges[i].y) < Same && std::abs(edges[j].z - edges[i].z) < Same)
						edges[i].open = edges[j].open = false;
				}
			}
			for (const auto& edge : edges)
			{
				if (edge.open)
					open[edge.part][edge.a] = open[edge.part][edge.b] = true;
			}
			return open;
		}

		struct Other
		{
			std::uint32_t body;
			double surface;
			double flow[2];
		};
	}

	void Join(std::vector<Part>& parts, const std::vector<Outlined>& areas, const std::vector<recipe::LiquidBody>& bodies, const Ground& ground, std::vector<int>& order)
	{
		order.assign(bodies.size(), 0);
		double deepest = 0.0;
		for (const auto& body : bodies)
			deepest = std::max(deepest, body.low);
		// the others as they are before anything's joined
		Surfaces before;
		for (const auto& part : parts)
			before.Add(static_cast<std::int32_t>(std::floor(part.corner[0] / Surfaces::Size)), static_cast<std::int32_t>(std::floor(part.corner[1] / Surfaces::Size)), std::make_shared<const Surface>(part.corner, part.near));
		std::set<std::pair<std::uint32_t, std::uint32_t>> over;

		for (auto which : {&Part::near, &Part::far})
		{
			const auto open = OpenCorners(parts, which);
			for (std::size_t p = 0; p < parts.size(); ++p)
			{
				auto& made = parts[p].*which;
				const auto& corner = parts[p].corner;
				const auto& bounds = before.All()[p]->Bounds();
				std::vector<const Outlined*> level;
				for (const auto& a : areas)
				{
					if (a.area->areaMin[0] <= bounds.max[0] && a.area->areaMax[0] >= bounds.min[0] && a.area->areaMin[1] <= bounds.max[1] && a.area->areaMax[1] >= bounds.min[1] &&
						a.area->surface >= bounds.min[2] - Reach - deepest && a.area->surface <= bounds.max[2] + Reach)
						level.push_back(&a);
				}
				struct Of
				{
					std::uint32_t body = recipe::NoLiquid, other = recipe::NoLiquid;
				};
				std::vector<Of> of(made.corners.size());
				for (const auto& triangle : made.triangles)
				{
					for (const auto c : triangle.corners)
					{
						of[c].body = triangle.body;
						if (triangle.other != recipe::NoLiquid)
							of[c].other = triangle.other;
					}
				}
				std::vector<std::optional<Other>> others(made.corners.size());
				for (std::size_t c = 0; c < made.corners.size(); ++c)
				{
					auto& at = made.corners[c];
					std::ranges::copy(at.flow, at.ripples);
					const double x = corner[0] + at.x, y = corner[1] + at.y, z = corner[2] + at.z;
					auto& other = others[c];
					const auto nearer = [&](double surface) { return std::abs(surface - z) <= Reach && (!other || std::abs(surface - z) < std::abs(other->surface - z)); };
					// one that's only over it once it's let down
					std::optional<double> under;
					const double low = of[c].body < bodies.size() ? bodies[of[c].body].low : 0.0;
					for (const auto* a : level)
					{
						double height;
						if (a->area->surface < z - Reach && a->area->surface > z - Reach - low && a->area->surface > under.value_or(-1e300) && a->area->Inside(x, y) &&
							!(ground(x, y, a->area->surface, height) && height > a->area->surface - Shallow))
							under = a->area->surface;
						if (nearer(a->area->surface) && a->area->Inside(x, y) && !(ground(x, y, a->area->surface, height) && height > a->area->surface - Shallow))
							other = Other{a->area->body, a->area->surface, {0.0, 0.0}};
					}
					if (of[c].other != recipe::NoLiquid)
					{
						before.Near({{x, y, z - Reach}, {x, y, z + Reach}}, [&](const Surface& surface) {
							if (Place place; surface.At(x, y, z, place, of[c].other) && nearer(place.surface))
								other = Other{place.body, place.surface, {place.flow[0], place.flow[1]}};
						});
					}
					if (!other || other->body == of[c].body)
					{
						other.reset();
						at.share = 0.0f;
						at.other = under.has_value();
						at.otherHeight = under.value_or(0.0);
						continue;
					}
					if (open[p][c])
						at.share = 1.0f;
					// the higher of the two, and the other's where it's all of it
					const double share = at.share;
					at.z = static_cast<float>(std::lerp(std::max(z, other->surface), other->surface, share) - corner[2]);
					// even in how many times slower it gets where the other's still
					const double left = 1.0 - std::min(share * 2.0, 1.0), turned = 1.0 - left * left;
					for (int axis = 0; axis < 2; ++axis)
					{
						at.ripples[axis] = static_cast<float>(std::lerp(double{at.flow[axis]}, other->flow[axis], turned));
						at.flow[axis] = static_cast<float>(std::lerp(double{at.flow[axis]}, other->flow[axis], share));
					}
					at.otherHeight = other->surface;
					at.other = true;
				}
				// a corner on the bank goes by the ones beside it: the other's surface is over it too once this one's let down
				std::vector<std::optional<double>> beside(made.corners.size());
				for (const auto& triangle : made.triangles)
				{
					for (const auto from : triangle.corners)
					{
						for (const auto to : triangle.corners)
						{
							if (made.corners[from].other && !made.corners[to].other)
								beside[to] = std::max(beside[to].value_or(-1e300), made.corners[from].otherHeight);
						}
					}
				}
				for (std::size_t c = 0; c < beside.size(); ++c)
				{
					if (beside[c])
						made.corners[c].other = true, made.corners[c].otherHeight = std::min(*beside[c], corner[2] + made.corners[c].z);
				}
				for (auto& triangle : made.triangles)
				{
					triangle.other = recipe::NoLiquid;
					float most = 0.0f;
					for (const auto c : triangle.corners)
					{
						if (others[c] && made.corners[c].share > most)
						{
							most = made.corners[c].share;
							triangle.other = others[c]->body;
						}
					}
					if (triangle.other != recipe::NoLiquid)
						over.emplace(triangle.body, triangle.other);
				}
			}
		}
		// some go round
		for (int round = 0; round < 32; ++round)
		{
			bool same = true;
			for (const auto& [body, other] : over)
			{
				if (body < order.size() && other < order.size() && order[body] <= order[other])
				{
					order[body] = order[other] + 1;
					same = false;
				}
			}
			if (same)
				break;
		}
	}

	namespace
	{
		/// Over how many units two run into each other on each side of the line between them, at most
		double HalfOf(const recipe::LiquidBody& a, const recipe::LiquidBody& b)
		{
			return std::max(std::min(a.blend, b.blend), 2.0) * 0.5;
		}

		struct Line
		{
			std::array<double, 2> from, to;
		};

		/// What of a ring's sides lies on another's, in its order
		std::vector<Line> Shared(const Area::Ring& ring, const std::vector<Area::Ring>& others)
		{
			constexpr double Beside = 1.0;
			std::vector<Line> lines;
			for (std::size_t i = 0; i < ring.size(); ++i)
			{
				const auto &a = ring[i], &b = ring[(i + 1) % ring.size()];
				const double x = b[0] - a[0], y = b[1] - a[1], length = std::hypot(x, y);
				if (!(length > Beside))
					continue;
				std::vector<std::pair<double, double>> stretches;
				for (const auto& other : others)
				{
					for (std::size_t j = 0; j < other.size(); ++j)
					{
						const auto &c = other[j], &d = other[(j + 1) % other.size()];
						const auto along = [&](const auto& p) { return ((p[0] - a[0]) * x + (p[1] - a[1]) * y) / length; };
						const auto beside = [&](const auto& p) { return std::abs((p[1] - a[1]) * x - (p[0] - a[0]) * y) / length; };
						if (beside(c) > Beside || beside(d) > Beside)
							continue;
						const auto [low, high] = std::minmax({along(c), along(d)});
						if (const double from = std::max(low, 0.0), to = std::min(high, length); to - from > Beside)
							stretches.emplace_back(from, to);
					}
				}
				std::ranges::sort(stretches);
				double done = 0.0;
				for (auto [from, to] : stretches)
				{
					from = std::max(from, done);
					if (to - from <= Beside)
						continue;
					lines.push_back({{a[0] + x * from / length, a[1] + y * from / length}, {a[0] + x * to / length, a[1] + y * to / length}});
					done = to;
				}
			}
			return lines;
		}

		/// False when none of it's in the rectangle
		bool Clip(Line& line, const std::array<double, 2>& low, const std::array<double, 2>& high)
		{
			double from = 0.0, to = 1.0;
			for (std::size_t axis = 0; axis < 2; ++axis)
			{
				const double start = line.from[axis], by = line.to[axis] - start;
				if (by == 0.0)
				{
					if (start < low[axis] || start > high[axis])
						return false;
					continue;
				}
				const auto [in, out] = std::minmax({(low[axis] - start) / by, (high[axis] - start) / by});
				from = std::max(from, in);
				to = std::min(to, out);
			}
			if (!(to > from))
				return false;
			const auto at = [&](double t) { return std::array{line.from[0] + (line.to[0] - line.from[0]) * t, line.from[1] + (line.to[1] - line.from[1]) * t}; };
			line = {at(from), at(to)};
			return true;
		}
	}

	std::optional<std::array<double, 2>> TouchAt(const std::vector<Area::Ring>& a, const std::vector<Area::Ring>& b)
	{
		for (const auto& ring : a)
		{
			if (const auto lines = Shared(ring, b); !lines.empty())
				return std::array{(lines[0].from[0] + lines[0].to[0]) * 0.5, (lines[0].from[1] + lines[0].to[1]) * 0.5};
		}
		return std::nullopt;
	}

	std::vector<Part> Between(const std::vector<Outlined>& areas, const std::vector<recipe::LiquidBody>& bodies, const std::array<double, 2>& low, const std::array<double, 2>& high)
	{
		/// The furthest corners of a strip are apart
		constexpr double Long = 4096.0;
		std::vector<Part> parts;
		for (std::size_t i = 0; i < areas.size(); ++i)
		{
			for (std::size_t j = 0; j < areas.size(); ++j)
			{
				const auto &a = areas[i], &b = areas[j];
				if (i == j || std::abs(a.area->surface - b.area->surface) > 0.5 || bodies[a.area->body].material == bodies[b.area->body].material || a.area->areaMin[0] > b.area->areaMax[0] + 1.0 ||
					a.area->areaMax[0] < b.area->areaMin[0] - 1.0 || a.area->areaMin[1] > b.area->areaMax[1] + 1.0 || a.area->areaMax[1] < b.area->areaMin[1] - 1.0)
					continue;
				const double half = HalfOf(bodies[a.area->body], bodies[b.area->body]);
				for (const auto& ring : a.rings)
				{
					// a's, over b's side
					auto lines = Shared(ring, b.rings);
					std::erase_if(lines, [&](Line& line) { return !Clip(line, low, high); });
					const auto joined = [](const Line& p, const Line& q) { return std::hypot(q.from[0] - p.to[0], q.from[1] - p.to[1]) < Same; };
					const auto out = [&](const Line& line) {
						const double x = line.to[1] - line.from[1], y = line.from[0] - line.to[0], length = std::hypot(x, y);
						const std::array way{x / length, y / length};
						const double mx = (line.from[0] + line.to[0]) * 0.5, my = (line.from[1] + line.to[1]) * 0.5;
						return b.area->Inside(mx + way[0] * 2.0, my + way[1] * 2.0) ? way : std::array{-way[0], -way[1]};
					};
					for (std::size_t l = 0; l < lines.size(); ++l)
					{
						const auto& line = lines[l];
						const auto own = out(line);
						// the same way out where two meet, no gap and nothing twice
						const auto meet = [&](bool there, const Line& next) {
							if (!there)
								return std::array{own[0] * half, own[1] * half};
							const auto its = out(next);
							const double x = own[0] + its[0], y = own[1] + its[1], square = std::max(x * x + y * y, 0.5);
							return std::array{x * 2.0 * half / square, y * 2.0 * half / square};
						};
						const auto &previous = lines[(l + lines.size() - 1) % lines.size()], &next = lines[(l + 1) % lines.size()];
						const auto from = meet(lines.size() > 1 && joined(previous, line), previous), to = meet(lines.size() > 1 && joined(line, next), next);
						Part part{{line.from[0], line.from[1], a.area->surface}, {}, {}};
						const double x = line.to[0] - line.from[0], y = line.to[1] - line.from[1];
						const int count = std::clamp(static_cast<int>(std::ceil(std::hypot(x, y) / Long)), 1, 4096);
						for (int k = 0; k <= count; ++k)
						{
							const double t = static_cast<double>(k) / count, ox = std::lerp(from[0], to[0], t), oy = std::lerp(from[1], to[1], t);
							const auto depth = static_cast<float>(a.area->surface - a.area->bottom);
							part.near.corners.push_back({static_cast<float>(x * t), static_cast<float>(y * t), 0.0f, depth, {0.0f, 0.0f}, 0.5f, a.area->surface});
							part.near.corners.push_back({static_cast<float>(x * t + ox), static_cast<float>(y * t + oy), 0.0f, depth, {0.0f, 0.0f}, 1.0f, a.area->surface});
							if (!k)
								continue;
							const auto at = static_cast<std::uint32_t>(k * 2);
							const bool left = x * oy - y * ox > 0.0;
							const auto add = [&](std::uint32_t p, std::uint32_t q, std::uint32_t r) {
								part.near.triangles.push_back({{p, left ? q : r, left ? r : q}, a.area->body, b.area->body, 1});
							};
							add(at - 2, at, at + 1);
							add(at - 2, at + 1, at - 1);
						}
						part.far = part.near;
						parts.push_back(std::move(part));
					}
				}
			}
		}
		return parts;
	}
}
