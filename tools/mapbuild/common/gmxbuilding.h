#pragma once

// Buildings (gmxmap.h) made into triangles from their outlines: walls with their style's windows fitted to them, and a
// flat roof with a parapet or a pitched one. A pitched roof is the hip or gable over the smallest rectangle around the
// outline, cut to it, so any outline has one.
// Header only

#include "gmxmap.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace gmxbuilding
{
	struct Point
	{
		float x, y;
	};

	struct Vertex
	{
		float position[3];
		float normal[3];
		/// In texels
		float uv[2];
		std::uint32_t colour;
	};

	/// The smallest rectangle around the outline: its middle, the way its long side goes and half its sides
	inline void Rectangle(const std::vector<Point>& outline, Point& middle, Point& along, float& halfLong, float& halfShort)
	{
		float best = 1e30f;
		const auto n = outline.size();
		for (std::size_t i = 0; i < n; ++i)
		{
			const Point &p = outline[i], &q = outline[(i + 1) % n];
			float dx = q.x - p.x, dy = q.y - p.y, length = std::sqrt(dx * dx + dy * dy);
			if (length < 1.0f)
				continue;
			dx /= length, dy /= length;
			float low[2] = {1e30f, 1e30f}, high[2] = {-1e30f, -1e30f};
			for (const auto& r : outline)
			{
				const float at[2] = {r.x * dx + r.y * dy, r.y * dx - r.x * dy};
				for (int k = 0; k < 2; ++k)
					low[k] = std::min(low[k], at[k]), high[k] = std::max(high[k], at[k]);
			}
			const float wide = high[0] - low[0], deep = high[1] - low[1];
			if (wide * deep >= best)
				continue;
			best = wide * deep;
			const float s = (low[0] + high[0]) * 0.5f, t = (low[1] + high[1]) * 0.5f;
			middle = {s * dx - t * dy, s * dy + t * dx};
			along = wide >= deep ? Point{dx, dy} : Point{-dy, dx};
			halfLong = std::max(wide, deep) * 0.5f;
			halfShort = std::min(wide, deep) * 0.5f;
		}
	}

	/// Hands add a convex face of count vertices, clockwise seen from the front, with its material
	template <class Add>
	class Maker
	{
	public:
		Maker(const gmxmap::Building& building, const gmxmap::BuildingPoint* points, const gmxmap::BuildingStyle& style, bool full, Add& add)
			: building_(building), style_(style), full_(full), add_(add)
		{
			outline_.reserve(building.pointCount);
			for (int i = 0; i < building.pointCount; ++i)
				outline_.push_back({static_cast<float>(points[i].x), static_cast<float>(points[i].y)});
			tint_ = style.tintCount ? style.tints[building.seed % std::min(style.tintCount, gmxmap::BuildingTints)] : 0xFFFFFFFFu;
		}

		void Make()
		{
			if (outline_.size() < 3)
				return;
			const bool pitched = building_.roof != gmxmap::RoofFlat;
			if (pitched)
				FindPlanes();
			Walls(pitched ? 0.0f : style_.parapet);
			if (pitched)
				PitchedRoof();
			else
				FlatRoof();
		}

	private:
		struct Plane
		{
			/// How far in from a side of the rectangle a point is: x * p.x + y * p.y + c. The roof's height is the least of
			/// its planes' times the pitch
			float x, y, c;
			float At(const Point& p) const { return x * p.x + y * p.y + c; }
		};

		static std::uint32_t Mix(std::uint32_t a, std::uint32_t b)
		{
			a ^= b * 0x9E3779B9u;
			a ^= a >> 16;
			a *= 0x85EBCA6Bu;
			return a ^ (a >> 13);
		}

		static std::uint32_t Shade(std::uint32_t colour, float by)
		{
			auto part = [&](int shift) { return static_cast<std::uint32_t>(static_cast<float>((colour >> shift) & 255u) * by) << shift; };
			return 0xFF000000u | part(16) | part(8) | part(0);
		}

		/// The face, turned to face the way of its normal
		void Face(std::uint32_t material, Vertex* vertices, int count, bool collides)
		{
			if (material == gmxmap::NoIndex)
				return;
			const float *a = vertices[0].position, *b = vertices[1].position, *c = vertices[2].position;
			const float u[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, v[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
			const float* n = vertices[0].normal;
			const float facing = (u[1] * v[2] - u[2] * v[1]) * n[0] + (u[2] * v[0] - u[0] * v[2]) * n[1] + (u[0] * v[1] - u[1] * v[0]) * n[2];
			if (facing > 0.0f)
				std::reverse(vertices, vertices + count);
			add_(material, vertices, count, collides && full_);
		}

		/// A wall's rectangle from p to q, bottom to top
		void Wall(std::uint32_t material, const Point& p, const Point& q, float bottom, float top, float u0, float u1, float v0, float v1,
			float nx, float ny, std::uint32_t low, std::uint32_t high)
		{
			if (top - bottom < 0.5f)
				return;
			Vertex v[4] = {{{p.x, p.y, top}, {nx, ny, 0}, {u0, v0}, high}, {{q.x, q.y, top}, {nx, ny, 0}, {u1, v0}, high},
				{{q.x, q.y, bottom}, {nx, ny, 0}, {u1, v1}, low}, {{p.x, p.y, bottom}, {nx, ny, 0}, {u0, v1}, low}};
			Face(material, v, 4, true);
		}

		void Walls(float parapet)
		{
			const auto n = outline_.size();
			const float storeyHeight = std::max(style_.storeyHeight, 16.0f), bayWidth = std::max(style_.bayWidth, 16.0f);
			const float high = std::max(building_.eave - building_.floor, 16.0f);
			const int storeys = std::max(1, static_cast<int>(std::lround(high / storeyHeight)));
			const float storey = high / static_cast<float>(storeys);
			const bool shop = style_.ground != gmxmap::NoIndex;
			// the texture's top left corner is plain wall
			const float plain = 2.0f;
			for (std::size_t i = 0; i < n; ++i)
			{
				const Point &p = outline_[i], &q = outline_[(i + 1) % n];
				float dx = q.x - p.x, dy = q.y - p.y;
				const float length = std::sqrt(dx * dx + dy * dy);
				if (length < 0.5f)
					continue;
				const float nx = dy / length, ny = -dx / length;
				const int bays = length < bayWidth * 0.6f ? 0 : std::max(1, static_cast<int>(std::lround(length / bayWidth)));
				const auto random = Mix(building_.seed, static_cast<std::uint32_t>(i) + 1u);
				auto across = [&](const float texels[2], int tiles, float& u0, float& u1) {
					u0 = bays ? static_cast<float>(random % static_cast<std::uint32_t>(std::max(tiles, 1))) * texels[0] : plain;
					u1 = u0 + static_cast<float>(bays) * texels[0];
				};
				float u0, u1;
				const auto dark = Shade(tint_, 0.72f);
				float from = building_.floor;
				if (shop)
				{
					across(style_.groundTexels, style_.groundTiles, u0, u1);
					Wall(style_.ground, p, q, from, from + storey, u0, u1, bays ? 0.0f : plain, bays ? style_.groundTexels[1] : plain, nx, ny, dark, tint_);
					from += storey;
				}
				across(style_.wallTexels, style_.wallTiles, u0, u1);
				const float rows = static_cast<float>(storeys - (shop ? 1 : 0));
				Wall(style_.wall, p, q, from, building_.eave, u0, u1, bays ? 0.0f : plain, bays ? rows * style_.wallTexels[1] : plain, nx, ny,
					shop || storeys > 3 ? tint_ : dark, tint_);
				// down to the ground where it slopes away, and up round a flat roof
				Wall(style_.wall, p, q, building_.ground, building_.floor, plain, plain, plain, plain, nx, ny, dark, dark);
				Wall(style_.wall, p, q, building_.eave, building_.eave + parapet, plain, plain, plain, plain, nx, ny, tint_, tint_);
			}
		}

		void FindPlanes()
		{
			Point middle{}, along{1, 0};
			float halfLong = 0.0f, halfShort = 0.0f;
			Rectangle(outline_, middle, along, halfLong, halfShort);
			const Point across{-along.y, along.x};
			auto side = [&](const Point& way, float half) {
				planes_.push_back({-way.x, -way.y, half + way.x * middle.x + way.y * middle.y});
				planes_.push_back({way.x, way.y, half - way.x * middle.x - way.y * middle.y});
			};
			side(across, halfShort);
			if (building_.roof == gmxmap::RoofHipped)
				side(along, halfLong);
			// a big one is flat on top
			planes_.push_back({0, 0, gmxmap::BuildingMostRoof / std::max(style_.pitch, 0.01f)});
		}

		float Inside(const Point& p) const
		{
			float least = 1e30f;
			for (const auto& plane : planes_)
				least = std::min(least, plane.At(p));
			return least;
		}

		/// The outline moved out by a distance, or in
		std::vector<Point> Moved(float by) const
		{
			const auto n = outline_.size();
			std::vector<Point> out(n);
			auto normal = [&](std::size_t i) {
				const Point &p = outline_[i], &q = outline_[(i + 1) % n];
				const float dx = q.x - p.x, dy = q.y - p.y, length = std::max(std::sqrt(dx * dx + dy * dy), 0.001f);
				return Point{dy / length, -dx / length};
			};
			for (std::size_t i = 0; i < n; ++i)
			{
				const Point a = normal((i + n - 1) % n), b = normal(i);
				const float scale = by / std::max(1.0f + a.x * b.x + a.y * b.y, 0.35f);
				out[i] = {outline_[i].x + (a.x + b.x) * scale, outline_[i].y + (a.y + b.y) * scale};
			}
			return out;
		}

		/// A polygon that goes anticlockwise, in triangles that do
		static void Triangulate(const std::vector<Point>& polygon, std::vector<Point>& triangles)
		{
			std::vector<std::uint32_t> left(polygon.size());
			for (std::uint32_t i = 0; i < left.size(); ++i)
				left[i] = i;
			auto turn = [](const Point& a, const Point& b, const Point& c) { return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x); };
			while (left.size() > 3)
			{
				const auto n = left.size();
				std::size_t ear = n;
				for (std::size_t i = 0; i < n && ear == n; ++i)
				{
					const Point &a = polygon[left[(i + n - 1) % n]], &b = polygon[left[i]], &c = polygon[left[(i + 1) % n]];
					if (turn(a, b, c) <= 0.0f)
						continue;
					bool empty = true;
					for (std::size_t k = 0; k < n && empty; ++k)
					{
						if (k == i || k == (i + 1) % n || k == (i + n - 1) % n)
							continue;
						const Point& p = polygon[left[k]];
						auto on = [&](const Point& q) { return p.x == q.x && p.y == q.y; };
						// one on the side it's cut along is in the way too
						empty = on(a) || on(b) || on(c) || !(turn(a, b, p) >= 0.0f && turn(b, c, p) >= 0.0f && turn(c, a, p) >= 0.0f);
					}
					if (empty)
						ear = i;
				}
				// a corner that's no corner, or an outline that crosses itself: it goes without a triangle
				const bool none = ear == n;
				if (none)
				{
					ear = 0;
					for (std::size_t i = 1; i < n; ++i)
					{
						auto size = [&](std::size_t k) { return std::abs(turn(polygon[left[(k + n - 1) % n]], polygon[left[k]], polygon[left[(k + 1) % n]])); };
						if (size(i) < size(ear))
							ear = i;
					}
				}
				else
				{
					for (auto k : {(ear + n - 1) % n, ear, (ear + 1) % n})
						triangles.push_back(polygon[left[k]]);
				}
				left.erase(left.begin() + static_cast<std::ptrdiff_t>(ear));
			}
			for (auto k : left)
				triangles.push_back(polygon[k]);
		}

		std::uint32_t RoofShade() const { return Shade(0xFFFFFFFFu, 0.8f + 0.2f * static_cast<float>(Mix(building_.seed, 77u) & 255u) / 255.0f); }

		void FlatRoof()
		{
			std::vector<Point> triangles;
			Triangulate(outline_, triangles);
			const float scale = std::max(style_.roofScale, 0.01f);
			const float z = full_ ? building_.eave : building_.eave + style_.parapet;
			const auto shade = RoofShade();
			for (std::size_t t = 0; t + 2 < triangles.size(); t += 3)
			{
				Vertex v[3];
				for (int k = 0; k < 3; ++k)
				{
					const Point& p = triangles[t + static_cast<std::size_t>(k)];
					v[k] = {{p.x, p.y, z}, {0, 0, 1}, {p.x / scale, -p.y / scale}, shade};
				}
				Face(style_.roofFlat, v, 3, true);
			}
			if (!full_ || style_.parapet < 1.0f)
				return;
			// the parapet's top and its inside
			const float thick = 10.0f, top = building_.eave + style_.parapet, plain = 2.0f;
			const auto in = Moved(-thick);
			const auto n = outline_.size();
			for (std::size_t i = 0; i < n; ++i)
			{
				const Point &p = outline_[i], &q = outline_[(i + 1) % n], &r = in[(i + 1) % n], &s = in[i];
				const float dx = q.x - p.x, dy = q.y - p.y, length = std::max(std::sqrt(dx * dx + dy * dy), 0.001f);
				Vertex cap[4] = {{{p.x, p.y, top}, {0, 0, 1}, {plain, plain}, tint_}, {{q.x, q.y, top}, {0, 0, 1}, {plain, plain}, tint_},
					{{r.x, r.y, top}, {0, 0, 1}, {plain, plain}, tint_}, {{s.x, s.y, top}, {0, 0, 1}, {plain, plain}, tint_}};
				Face(style_.wall, cap, 4, false);
				Wall(style_.wall, s, r, building_.eave, top, plain, plain, plain, plain, -dy / length, dx / length, Shade(tint_, 0.72f), tint_);
			}
		}

		void PitchedRoof()
		{
			const float pitch = std::max(style_.pitch, 0.01f), scale = std::max(style_.roofScale, 0.01f), slant = std::sqrt(1.0f + pitch * pitch);
			const float over = full_ ? style_.overhang : 0.0f;
			const auto edge = over > 0.0f ? Moved(over) : outline_;
			const auto shade = RoofShade();
			std::vector<Point> triangles, piece, cut;
			Triangulate(edge, triangles);
			for (std::size_t t = 0; t + 2 < triangles.size(); t += 3)
			{
				for (std::size_t k = 0; k < planes_.size(); ++k)
				{
					// where this plane is the lowest
					const auto& plane = planes_[k];
					piece.assign(triangles.begin() + static_cast<std::ptrdiff_t>(t), triangles.begin() + static_cast<std::ptrdiff_t>(t + 3));
					for (std::size_t other = 0; other < planes_.size() && piece.size() >= 3; ++other)
					{
						if (other == k)
							continue;
						cut.clear();
						for (std::size_t i = 0; i < piece.size(); ++i)
						{
							const Point &p = piece[i], &q = piece[(i + 1) % piece.size()];
							const float a = planes_[other].At(p) - plane.At(p), b = planes_[other].At(q) - plane.At(q);
							if (a >= 0.0f)
								cut.push_back(p);
							if ((a > 0.0f && b < 0.0f) || (a < 0.0f && b > 0.0f))
								cut.push_back({p.x + (q.x - p.x) * a / (a - b), p.y + (q.y - p.y) * a / (a - b)});
						}
						piece.swap(cut);
					}
					if (piece.size() < 3 || piece.size() > 12)
						continue;
					float area = 0.0f;
					for (std::size_t i = 0; i < piece.size(); ++i)
						area += piece[i].x * piece[(i + 1) % piece.size()].y - piece[(i + 1) % piece.size()].x * piece[i].y;
					if (std::abs(area) < 2.0f)
						continue;
					const bool top = plane.x == 0.0f && plane.y == 0.0f;
					const float normal[3] = {top ? 0.0f : -pitch * plane.x / slant, top ? 0.0f : -pitch * plane.y / slant, top ? 1.0f : 1.0f / slant};
					Vertex v[12];
					for (std::size_t i = 0; i < piece.size(); ++i)
					{
						const Point& p = piece[i];
						const float in = plane.At(p);
						const float u = top ? p.x : p.y * plane.x - p.x * plane.y, down = top ? -p.y : -in * slant;
						v[i] = {{p.x, p.y, building_.eave + in * pitch}, {normal[0], normal[1], normal[2]}, {u / scale, down / scale}, shade};
					}
					Face(style_.roofPitched, v, static_cast<int>(piece.size()), true);
				}
			}
			// the walls on up to the roof, and the roof's underside past them
			const auto n = outline_.size();
			std::vector<float> stops;
			for (std::size_t i = 0; i < n; ++i)
			{
				const Point &p = outline_[i], &q = outline_[(i + 1) % n], &r = edge[(i + 1) % n], &s = edge[i];
				const float dx = q.x - p.x, dy = q.y - p.y, length = std::sqrt(dx * dx + dy * dy);
				if (length < 0.5f)
					continue;
				const float nx = dy / length, ny = -dx / length;
				stops.assign({0.0f, 1.0f});
				for (std::size_t a = 0; a < planes_.size(); ++a)
				{
					for (std::size_t b = a + 1; b < planes_.size(); ++b)
					{
						const float from = planes_[a].At(p) - planes_[b].At(p), to = planes_[a].At(q) - planes_[b].At(q);
						if ((from > 0.01f && to < -0.01f) || (from < -0.01f && to > 0.01f))
							stops.push_back(from / (from - to));
					}
				}
				std::sort(stops.begin(), stops.end());
				for (std::size_t k = 0; k + 1 < stops.size(); ++k)
				{
					if (stops[k + 1] - stops[k] < 0.001f)
						continue;
					auto between = [&](const Point& a, const Point& b, float t) { return Point{a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t}; };
					const Point a = between(p, q, stops[k]), b = between(p, q, stops[k + 1]);
					const float za = std::max(building_.eave + Inside(a) * pitch, building_.eave), zb = std::max(building_.eave + Inside(b) * pitch, building_.eave);
					if (za - building_.eave > 0.5f || zb - building_.eave > 0.5f)
					{
						const float plain = 2.0f;
						Vertex v[4] = {{{a.x, a.y, za}, {nx, ny, 0}, {plain, plain}, tint_}, {{b.x, b.y, zb}, {nx, ny, 0}, {plain, plain}, tint_},
							{{b.x, b.y, building_.eave}, {nx, ny, 0}, {plain, plain}, tint_}, {{a.x, a.y, building_.eave}, {nx, ny, 0}, {plain, plain}, tint_}};
						// a gable end's corners are on its base
						if (za - building_.eave <= 0.5f)
							Face(style_.wall, v + 1, 3, true);
						else if (zb - building_.eave <= 0.5f)
						{
							v[1] = v[2];
							v[2] = v[3];
							Face(style_.wall, v, 3, true);
						}
						else
							Face(style_.wall, v, 4, true);
					}
					if (over > 0.0f)
					{
						const Point c = between(s, r, stops[k + 1]), d = between(s, r, stops[k]);
						const auto dim = Shade(0xFFFFFFFFu, 0.7f);
						Vertex v[4] = {{{a.x, a.y, za}, {0, 0, -1}, {2, 2}, dim}, {{b.x, b.y, zb}, {0, 0, -1}, {2, 2}, dim},
							{{c.x, c.y, building_.eave + Inside(c) * pitch}, {0, 0, -1}, {2, 2}, dim},
							{{d.x, d.y, building_.eave + Inside(d) * pitch}, {0, 0, -1}, {2, 2}, dim}};
						Face(style_.wall, v, 4, false);
					}
				}
			}
		}

		const gmxmap::Building& building_;
		const gmxmap::BuildingStyle& style_;
		bool full_;
		Add& add_;
		std::uint32_t tint_ = 0xFFFFFFFFu;
		std::vector<Point> outline_;
		std::vector<Plane> planes_;
	};

	/// full: as it is near, else without its eaves and its parapet's inside, and nothing of it collides
	template <class Add>
	void Make(const gmxmap::Building& building, const gmxmap::BuildingPoint* points, const gmxmap::BuildingStyle& style, bool full, Add&& add)
	{
		Maker<std::remove_reference_t<Add>>(building, points, style, full, add).Make();
	}
}
