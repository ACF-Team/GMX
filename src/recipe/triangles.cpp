#include "recipe/triangles.h"

#include "clipper2/clipper.triangulation.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <tuple>

namespace gmx::recipe
{
	using Clipper2Lib::Path64;
	using Clipper2Lib::Paths64;
	using Clipper2Lib::Point64;

	namespace
	{
		/// Corners over which Clipper's own triangulation goes first, and over which cutting ears takes too long
		constexpr std::size_t ManyCorners = 48, MostCorners = 4000;
		constexpr int MostPieces = 65536;
		/// What one takes with its edges, corners and heights, until the step's done
		constexpr std::uint64_t EachTriangle = 1024;

		double Distance(const Point64& a, const Point64& b)
		{
			return std::hypot(static_cast<double>(a.x - b.x), static_cast<double>(a.y - b.y));
		}

		bool Crosses(const Point64& a, const Point64& b, const Point64& c, const Point64& d)
		{
			if (a == c || a == d || b == c || b == d)
				return false;
			const auto p = Turn(a, b, c), q = Turn(a, b, d), r = Turn(c, d, a), s = Turn(c, d, b);
			if (((p > 0 && q < 0) || (p < 0 && q > 0)) && ((r > 0 && s < 0) || (r < 0 && s > 0)))
				return true;
			auto on = [](const Point64& u, const Point64& v, const Point64& w) {
				return std::min(u.x, v.x) <= w.x && w.x <= std::max(u.x, v.x) && std::min(u.y, v.y) <= w.y && w.y <= std::max(u.y, v.y);
			};
			return (!p && on(a, b, c)) || (!q && on(a, b, d)) || (!r && on(c, d, a)) || (!s && on(c, d, b));
		}

		/// Every triangle's edges, in order
		struct Edges
		{
			struct Edge
			{
				PointKey from, to;
				std::uint32_t triangle, side;
			};

			explicit Edges(const Triangles& triangles)
			{
				all.reserve(triangles.size() * 3);
				for (std::uint32_t t = 0; t < triangles.size(); ++t)
				{
					for (std::uint32_t k = 0; k < 3; ++k)
						all.push_back({KeyOf(triangles[t][k]), KeyOf(triangles[t][(k + 1) % 3]), t, k});
				}
				std::sort(all.begin(), all.end(), [](const Edge& a, const Edge& b) {
					return std::tie(a.from, a.to, a.triangle, a.side) < std::tie(b.from, b.to, b.triangle, b.side);
				});
			}

			const Edge* Find(const PointKey& from, const PointKey& to) const
			{
				const auto it = std::lower_bound(all.begin(), all.end(), std::tie(from, to), [](const Edge& e, const auto& key) { return std::tie(e.from, e.to) < key; });
				return it != all.end() && it->from == from && it->to == to ? &*it : nullptr;
			}

			std::vector<Edge> all;
		};

		/// Turns edges between two triangles until none has the other's corner in its circle
		void TurnEdges(Triangles& triangles, int rounds, const Budget& budget)
		{
			for (int round = 0; round < rounds && !budget.Stopped(); ++round)
			{
				const Edges edges(triangles);
				std::vector<char> used(triangles.size(), 0);
				bool turned = false;
				for (const Edges::Edge& edge : edges.all)
				{
					if (used[edge.triangle])
						continue;
					const Edges::Edge* other = edges.Find(edge.to, edge.from);
					if (!other || used[other->triangle] || edge.triangle == other->triangle)
						continue;
					auto& t = triangles[edge.triangle];
					auto& u = triangles[other->triangle];
					const Point64 a = t[edge.side], b = t[(edge.side + 1) % 3], c = t[(edge.side + 2) % 3], d = u[(other->side + 2) % 3];
					if (Turn(c, a, d) <= 0 || Turn(d, b, c) <= 0)
						continue;
					auto cotangent = [](const Point64& p, const Point64& q, const Point64& r) {
						const double ux = static_cast<double>(q.x - p.x), uy = static_cast<double>(q.y - p.y);
						const double vx = static_cast<double>(r.x - p.x), vy = static_cast<double>(r.y - p.y);
						return (ux * vx + uy * vy) / std::max(std::abs(ux * vy - uy * vx), 1.0);
					};
					if (cotangent(c, a, b) + cotangent(d, a, b) >= -1e-9)
						continue;
					t = {c, a, d};
					u = {d, b, c};
					used[edge.triangle] = used[other->triangle] = 1;
					turned = true;
				}
				if (!turned)
					break;
			}
		}

		/// Splits outside edges, the way piecesOf says
		void SplitEdges(Triangles& triangles, const PiecesOf& piecesOf, Budget& budget)
		{
			if (!piecesOf)
				return;
			const Edges edges(triangles);
			Triangles todo, done;
			todo.swap(triangles);
			while (!todo.empty() && !budget.Stopped())
			{
				const Triangle t = todo.back();
				todo.pop_back();
				bool split = false;
				for (std::size_t k = 0; k < 3 && !split; ++k)
				{
					const Point64 u = t[k], v = t[(k + 1) % 3], w = t[(k + 2) % 3];
					if (!edges.Find(KeyOf(u), KeyOf(v)) || edges.Find(KeyOf(v), KeyOf(u)))
						continue;
					const double pieces = piecesOf(u, v);
					if (pieces < 2.0 || pieces > MostPieces)
						continue;
					if (!budget.TakeForStep(static_cast<std::uint64_t>(pieces) * EachTriangle))
						break;
					const int n = static_cast<int>(pieces);
					Point64 last = u;
					for (int j = 1; j <= n; ++j)
					{
						const Point64 next = j == n ? v : Point64(u.x + (v.x - u.x) * j / n, u.y + (v.y - u.y) * j / n);
						if (Turn(last, next, w) > 0)
							todo.push_back({last, next, w});
						last = next;
					}
					split = true;
				}
				if (!split)
					done.push_back(t);
			}
			triangles.swap(done);
			TurnEdges(triangles, 4, budget);
		}

		/// Which triangles can have a place in them, in their order
		class Grid
		{
		public:
			explicit Grid(const Triangles& triangles)
			{
				for (const auto& t : triangles)
				{
					for (const auto& p : t)
					{
						low_ = {std::min(low_.x, p.x), std::min(low_.y, p.y)};
						high_ = {std::max(high_.x, p.x), std::max(high_.y, p.y)};
					}
				}
				across_ = std::clamp<std::int64_t>(static_cast<std::int64_t>(std::sqrt(static_cast<double>(triangles.size()))), 1, 256);
				cells_.resize(static_cast<std::size_t>(across_ * across_));
				for (std::uint32_t i = 0; i < triangles.size(); ++i)
				{
					const auto& t = triangles[i];
					const auto x0 = X(std::min({t[0].x, t[1].x, t[2].x})), x1 = X(std::max({t[0].x, t[1].x, t[2].x}));
					const auto y0 = Y(std::min({t[0].y, t[1].y, t[2].y})), y1 = Y(std::max({t[0].y, t[1].y, t[2].y}));
					for (auto y = y0; y <= y1; ++y)
					{
						for (auto x = x0; x <= x1; ++x)
							cells_[static_cast<std::size_t>(y * across_ + x)].push_back(i);
					}
				}
			}

			const std::vector<std::uint32_t>& At(const Point64& p) const
			{
				static const std::vector<std::uint32_t> none;
				if (p.x < low_.x || p.x > high_.x || p.y < low_.y || p.y > high_.y)
					return none;
				return cells_[static_cast<std::size_t>(Y(p.y) * across_ + X(p.x))];
			}

		private:
			std::int64_t Cell(std::int64_t v, std::int64_t low, std::int64_t high) const
			{
				return std::min(across_ - 1, static_cast<std::int64_t>(static_cast<double>(v - low) / static_cast<double>(high - low + 1) * static_cast<double>(across_)));
			}
			std::int64_t X(std::int64_t v) const { return Cell(v, low_.x, high_.x); }
			std::int64_t Y(std::int64_t v) const { return Cell(v, low_.y, high_.y); }

			Point64 low_{std::numeric_limits<std::int64_t>::max(), std::numeric_limits<std::int64_t>::max()};
			Point64 high_{std::numeric_limits<std::int64_t>::lowest(), std::numeric_limits<std::int64_t>::lowest()};
			std::int64_t across_ = 1;
			std::vector<std::vector<std::uint32_t>> cells_;
		};

		/// A ring with its holes joined into it, each by the shortest line that crosses nothing
		Path64 JoinHoles(Path64 ring, std::vector<Path64> holes, const Budget& budget)
		{
			auto furthest = [](const Path64& path) {
				auto x = std::numeric_limits<std::int64_t>::min();
				for (const auto& p : path)
					x = std::max(x, p.x);
				return x;
			};
			std::sort(holes.begin(), holes.end(), [&](const Path64& a, const Path64& b) { return furthest(a) > furthest(b); });
			for (std::size_t h = 0; h < holes.size(); ++h)
			{
				const auto& hole = holes[h];
				std::size_t bestRing = 0, bestHole = 0;
				double best = std::numeric_limits<double>::max();
				for (std::size_t j = 0; j < hole.size() && !budget.Stopped(); ++j)
				{
					for (std::size_t i = 0; i < ring.size(); ++i)
					{
						const Point64 &from = hole[j], &to = ring[i];
						const double distance = Distance(from, to);
						if (distance >= best)
							continue;
						// from inside the ring at that corner
						const Point64 &a = ring[(i + ring.size() - 1) % ring.size()], &b = ring[(i + 1) % ring.size()];
						const bool sharp = Turn(a, to, b) > 0, l = Turn(a, to, from) >= 0, r = Turn(to, b, from) >= 0;
						if (from != to && (sharp ? !(l && r) : !(l || r)))
							continue;
						bool clear = true;
						auto look = [&](const Path64& path) {
							for (std::size_t k = 0; k < path.size() && clear; ++k)
								clear = !Crosses(from, to, path[k], path[(k + 1) % path.size()]);
						};
						look(ring);
						for (std::size_t g = h; g < holes.size() && clear; ++g)
							look(holes[g]);
						if (clear)
							best = distance, bestRing = i, bestHole = j;
					}
				}
				if (best == std::numeric_limits<double>::max())
					continue;
				const auto at = ring.begin() + static_cast<std::ptrdiff_t>(bestRing);
				Path64 joined(ring.begin(), at + 1);
				for (std::size_t j = 0; j <= hole.size(); ++j)
					joined.push_back(hole[(bestHole + j) % hole.size()]);
				joined.insert(joined.end(), at, ring.end());
				ring.swap(joined);
			}
			return ring;
		}

		/// Ears cut off a ring, the least thin first
		void CutEars(Path64 ring, const Budget& budget, Triangles& out)
		{
			while (ring.size() > 3 && !budget.Stopped())
			{
				const std::size_t n = ring.size();
				std::size_t ear = n;
				double finest = -1.0;
				for (std::size_t i = 0; i < n && !budget.Stopped(); ++i)
				{
					const Point64 &a = ring[(i + n - 1) % n], &b = ring[i], &c = ring[(i + 1) % n];
					const auto turn = Turn(a, b, c);
					if (turn <= 0)
						continue;
					bool clear = true;
					for (std::size_t k = 0; k < n && clear; ++k)
					{
						const Point64& p = ring[k];
						if (p == a || p == b || p == c)
							continue;
						clear = !(Turn(a, b, p) >= 0 && Turn(b, c, p) >= 0 && Turn(c, a, p) >= 0);
					}
					if (!clear)
						continue;
					const double longest = std::max({Distance(a, b), Distance(b, c), Distance(a, c)});
					const double fine = static_cast<double>(turn) / (longest * longest);
					if (fine > finest)
						finest = fine, ear = i;
				}
				if (ear < n)
					out.push_back({ring[(ear + n - 1) % n], ring[ear], ring[(ear + 1) % n]});
				else
				{
					// a line back on itself: the flattest corner goes
					auto flattest = std::numeric_limits<std::int64_t>::max();
					for (std::size_t i = 0; i < n; ++i)
					{
						const auto turn = std::abs(Turn(ring[(i + n - 1) % n], ring[i], ring[(i + 1) % n]));
						if (turn < flattest)
							flattest = turn, ear = i;
					}
				}
				ring.erase(ring.begin() + static_cast<std::ptrdiff_t>(ear));
			}
			if (ring.size() == 3 && Turn(ring[0], ring[1], ring[2]) > 0)
				out.push_back({ring[0], ring[1], ring[2]});
		}
	}

	bool Triangulate(const Paths64& rings, const PiecesOf& piecesOf, Budget& budget, Triangles& out)
	{
		std::size_t corners = 0;
		double whole = 0.0;
		for (const auto& ring : rings)
		{
			corners += ring.size();
			whole += Clipper2Lib::Area(ring);
		}

		// Clipper 2.0.1 gets about one in a hundred wrong
		if (corners > ManyCorners)
		{
			Paths64 made;
			Triangles triangles;
			double covered = 0.0;
			if (Clipper2Lib::Triangulate(rings, made, true) == Clipper2Lib::TriangulateResult::success)
			{
				for (const auto& t : made)
				{
					if (t.size() != 3)
						continue;
					const auto turn = Turn(t[0], t[1], t[2]);
					covered += std::abs(static_cast<double>(turn)) * 0.5;
					if (turn > 0)
						triangles.push_back({t[0], t[1], t[2]});
					else if (turn < 0)
						triangles.push_back({t[0], t[2], t[1]});
				}
			}
			if (std::abs(covered - whole) <= 1e-7 * whole + 1e6)
			{
				SplitEdges(triangles, piecesOf, budget);
				out.insert(out.end(), triangles.begin(), triangles.end());
				return true;
			}
			if (corners > MostCorners)
				return false;
		}

		std::vector<Path64> outer;
		std::vector<std::vector<Path64>> holes;
		for (const auto& ring : rings)
		{
			if (Clipper2Lib::Area(ring) > 0)
				outer.push_back(ring);
		}
		holes.resize(outer.size());
		for (const auto& ring : rings)
		{
			if (Clipper2Lib::Area(ring) >= 0)
				continue;
			// the smallest one it's in
			std::size_t best = outer.size();
			double size = std::numeric_limits<double>::max();
			for (std::size_t o = 0; o < outer.size(); ++o)
			{
				bool in = true;
				for (const auto& p : ring)
				{
					const auto where = Clipper2Lib::PointInPolygon(p, outer[o]);
					if (where == Clipper2Lib::PointInPolygonResult::IsOn)
						continue;
					in = where == Clipper2Lib::PointInPolygonResult::IsInside;
					break;
				}
				if (in && Clipper2Lib::Area(outer[o]) < size)
					size = Clipper2Lib::Area(outer[o]), best = o;
			}
			if (best < outer.size())
				holes[best].push_back(ring);
		}

		double covered = 0.0;
		for (std::size_t o = 0; o < outer.size(); ++o)
		{
			Triangles triangles;
			CutEars(JoinHoles(outer[o], holes[o], budget), budget, triangles);
			SplitEdges(triangles, piecesOf, budget);
			TurnEdges(triangles, 12, budget);
			for (const auto& t : triangles)
				covered += static_cast<double>(Turn(t[0], t[1], t[2])) * 0.5;
			out.insert(out.end(), triangles.begin(), triangles.end());
		}
		return std::abs(covered - whole) <= 1e-5 * whole + 32e6;
	}

	void AddPoints(Triangles& triangles, const std::vector<std::pair<Point64, double>>& points, std::map<PointKey, double>& heights, double off,
		const Budget& budget)
	{
		constexpr std::size_t None = ~std::size_t{0};
		std::vector<char> done(points.size(), 0);
		// the triangle each was in last, and the triangles then: one in the same again has nothing new to say
		std::vector<std::size_t> in(points.size(), None);
		Triangles was;
		for (int round = 0; round < 10 && !budget.Stopped(); ++round)
		{
			// each triangle's worst
			struct Worst
			{
				double by;
				std::size_t point;
			};
			std::vector<Worst> worst(triangles.size(), {off, None});
			const Grid grid(triangles);
			for (std::size_t i = 0; i < points.size() && !budget.Stopped(); ++i)
			{
				if (done[i] || (in[i] != None && triangles[in[i]] == was[in[i]]))
					continue;
				const auto& [p, height] = points[i];
				in[i] = None;
				for (const auto t : grid.At(p))
				{
					const auto& q = triangles[t];
					const auto a = Turn(q[1], q[2], p), b = Turn(q[2], q[0], p), c = Turn(q[0], q[1], p);
					if (a < 0 || b < 0 || c < 0)
						continue;
					in[i] = t;
					const double all = static_cast<double>(a + b + c);
					// too near an edge
					if (static_cast<double>(std::min({a, b, c})) < 0.02 * all)
						break;
					const double there = (static_cast<double>(a) * heights[KeyOf(q[0])] + static_cast<double>(b) * heights[KeyOf(q[1])] +
						static_cast<double>(c) * heights[KeyOf(q[2])]) / all;
					if (std::abs(there - height) > worst[t].by)
						worst[t] = {std::abs(there - height), i};
					break;
				}
				if (in[i] == None)
					done[i] = 1;
			}
			const std::size_t count = triangles.size();
			was = triangles;
			for (std::size_t t = 0; t < count; ++t)
			{
				if (worst[t].point == None)
					continue;
				const auto& [p, height] = points[worst[t].point];
				done[worst[t].point] = 1;
				heights[KeyOf(p)] = height;
				const Triangle q = triangles[t];
				triangles[t] = {q[0], q[1], p};
				triangles.push_back({q[1], q[2], p});
				triangles.push_back({q[2], q[0], p});
			}
			if (triangles.size() == count)
				break;
			TurnEdges(triangles, 4, budget);
		}
	}
}
