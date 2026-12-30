#include "gmx/level/glow_walls.h"

#include "gmx/math/half.h"
#include "gmx/world/glow.h"

#include "gmxmap.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <optional>

namespace gmx::level
{
	namespace
	{
		/// Less upright than this it's a roof or a floor
		constexpr float MostTilt = 0.5f;
		/// What starts this much higher than others near it is on top of something, and lights the ground from there
		constexpr float GroundFloor = 160.0f;
		constexpr float NearSize = 1024.0f;

		struct Rectangle
		{
			float from[2], to[2];
			float low, high;
			float u[2], v[2];
			std::uint32_t colour;
			/// Its corners are its neighbours' too, and face outwards
			bool shared;
		};

		using Line = std::array<int, 4>;
		Line LineOf(const Rectangle& r)
		{
			auto whole = [](float at) { return static_cast<int>(std::lround(at)); };
			return {whole(r.from[0]), whole(r.from[1]), whole(r.to[0]), whole(r.to[1])};
		}

		/// The upright rectangle some triangles of one wall fill. Shorter where they don't fill it. False where they aren't upright
		bool RectangleOf(const std::vector<gmxsweep::Vertex>& vertices, std::span<const std::uint32_t> triangles, Rectangle& out)
		{
			float normal[3];
			gmxmap::UnpackNormal(vertices[triangles[0]].normal, normal[0], normal[1], normal[2]);
			const float level = std::hypot(normal[0], normal[1]);
			if (std::abs(normal[2]) > MostTilt || level < 1e-3f)
				return false;
			// to the right as one looks at it from outside
			const float along[2] = {-normal[1] / level, normal[0] / level};
			auto place = [&](std::uint32_t i) { return vertices[i].position[0] * along[0] + vertices[i].position[1] * along[1]; };
			float least = place(triangles[0]), most = least;
			out.low = out.high = vertices[triangles[0]].position[2];
			for (auto i : triangles)
			{
				const auto& v = vertices[i];
				const float at = place(i);
				if (at <= least)
				{
					least = at;
					std::copy_n(v.position, 2, out.from);
					out.u[0] = v.uv[0];
				}
				if (at >= most)
				{
					most = at;
					std::copy_n(v.position, 2, out.to);
					out.u[1] = v.uv[0];
				}
				if (v.position[2] >= out.high)
				{
					out.high = v.position[2];
					out.v[0] = v.uv[1];
				}
				if (v.position[2] <= out.low)
				{
					out.low = v.position[2];
					out.v[1] = v.uv[1];
				}
			}
			out.colour = vertices[triangles[0]].colour;
			const float length = std::max(std::hypot(out.to[0] - out.from[0], out.to[1] - out.from[1]), 1e-3f);
			out.shared = std::abs((out.to[0] - out.from[0]) * normal[0] + (out.to[1] - out.from[1]) * normal[1]) > 0.3f * length;
			float area = 0.0f;
			for (std::size_t t = 0; t + 2 < triangles.size(); t += 3)
			{
				const float s[3] = {place(triangles[t]), place(triangles[t + 1]), place(triangles[t + 2])};
				const float z[3] = {vertices[triangles[t]].position[2], vertices[triangles[t + 1]].position[2], vertices[triangles[t + 2]].position[2]};
				area += std::abs((s[1] - s[0]) * (z[2] - z[0]) - (s[2] - s[0]) * (z[1] - z[0])) * 0.5f;
			}
			const float whole = (most - least) * (out.high - out.low);
			if (whole < 1.0f || area < 1.0f)
				return false;
			if (const float filled = area / whole; filled < 0.95f)
			{
				out.high = out.low + (out.high - out.low) * filled;
				out.v[0] = out.v[1] + (out.v[0] - out.v[1]) * filled;
			}
			return true;
		}

		/// Calls fn with each upright rectangle of a part: two triangles beside each other where they're one's halves
		template <class Fn>
		void ForEachRectangle(const std::vector<gmxsweep::Vertex>& vertices, const gmxsweep::Part& part, Fn&& fn)
		{
			const std::span<const std::uint32_t> all(part.indices);
			for (std::size_t t = 0; t + 2 < all.size();)
			{
				std::size_t count = 3;
				if (t + 5 < all.size())
				{
					int shared = 0;
					for (std::size_t k = 0; k < 3; ++k)
						shared += std::ranges::count(all.subspan(t + 3, 3), all[t + k]) > 0;
					if (shared == 2 && vertices[all[t]].normal == vertices[all[t + 3]].normal)
						count = 6;
				}
				Rectangle r{};
				if (RectangleOf(vertices, all.subspan(t, count), r))
					fn(r);
				t += count;
			}
		}

		float LengthOf(const Rectangle& r) { return std::hypot(r.to[0] - r.from[0], r.to[1] - r.from[1]); }

		/// The far off box four sides after each other are of, GlowWallBox alone for one that doesn't glow. Nullopt where they aren't one's
		std::optional<GlowWall> BoxOf(std::span<const Rectangle> sides, std::span<const GlowSurface> surfaces)
		{
			constexpr float Near = 2.0f;
			// each goes down to the ground under it
			constexpr float Slope = 1024.0f, Tops = 64.0f;
			GlowWall box;
			const float first = LengthOf(sides[0]);
			const float along[2] = {(sides[0].to[0] - sides[0].from[0]) / first, (sides[0].to[1] - sides[0].from[1]) / first};
			float across = -1.0f, around = 0.0f, alike = 0.0f;
			for (const auto& side : sides)
			{
				const float length = LengthOf(side), dot = std::abs((side.to[0] - side.from[0]) * along[0] + (side.to[1] - side.from[1]) * along[1]);
				if (std::abs(side.low - sides[0].low) > Slope || std::abs(side.high - sides[0].high) > Tops)
					return std::nullopt;
				// they go as the first one or straight across it
				if (std::abs(dot - length) < Near && std::abs(length - first) < Near)
					alike += 1.0f;
				else if (dot < Near && (across < 0.0f || std::abs(length - across) < Near))
					across = length;
				else
					return std::nullopt;
				around += length;
				box.low += side.low / 4.0f;
				box.high += side.high / 4.0f;
				for (std::size_t axis = 0; axis < 2; ++axis)
					box.from[axis] += (side.from[axis] + side.to[axis]) / 8.0f;
			}
			if (across < 0.0f || alike != 2.0f)
				return std::nullopt;
			box.to[0] = first * 0.5f;
			box.to[1] = across * 0.5f;
			box.foot = box.low;
			box.texel[2] = std::atan2(along[1], along[0]);
			std::uint32_t lights[2]{};
			for (const auto& side : sides)
			{
				const float uv[2] = {side.u[0], side.v[0]};
				const auto far = world::ReadFarGlow(uv, side.colour);
				// as much brighter from above as the walls it stands for besides its own. building.lua's tiny ones are that many
				// times as wide each way as well
				const float times = std::exp2(static_cast<float>(far.above) / (side.shared ? 16.0f : 8.0f)) * LengthOf(side) / around;
				for (std::size_t k = 0; k < 2; ++k)
				{
					const auto which = static_cast<std::size_t>(far.materials[k]);
					const int light = far.materials[k] >= 0 && which < surfaces.size() ? surfaces[which].light : 0;
					if (!light)
						continue;
					lights[k] = static_cast<std::uint32_t>(light);
					box.texel[k] += far.shares[k] * times;
				}
			}
			box.what = GlowWallBox | lights[0] | lights[1] << 16;
			return box;
		}
	}

	PackedGlowWall Packed(const GlowWall& wall)
	{
		const bool box = (wall.what & GlowWallBox) != 0;
		PackedGlowWall out;
		std::copy_n(wall.from, 2, out.from);
		const float rest[10] = {wall.to[0] - (box ? 0.0f : wall.from[0]), wall.to[1] - (box ? 0.0f : wall.from[1]), wall.low, wall.high, wall.foot, wall.texel[0], wall.texel[1],
			wall.texel[2], wall.texel[3], 0.0f};
		std::ranges::transform(rest, out.rest, math::ToHalf);
		out.what = wall.what;
		return out;
	}

	std::vector<GlowWall> GlowWallsOf(const BuiltSweeps& built, std::span<const GlowSurface> surfaces)
	{
		std::vector<GlowWall> walls;
		// a wall's storeys are over each other, and maybe a plinth under them that doesn't glow
		std::map<Line, float> feet;
		std::map<std::array<int, 2>, float> lowest;
		auto squareOf = [](float x, float y) { return std::array{static_cast<int>(std::floor(x / NearSize)), static_cast<int>(std::floor(y / NearSize))}; };
		std::vector<Line> lines;
		for (const auto& part : built.parts)
		{
			const auto surface = part.material < surfaces.size() ? surfaces[part.material] : GlowSurface{};
			if (surface.far)
			{
				std::vector<Rectangle> sides;
				ForEachRectangle(built.vertices, part, [&](const Rectangle& r) {
					sides.push_back(r);
					if (sides.size() < 4)
						return;
					if (const auto box = BoxOf(std::span(sides).last(4), surfaces))
					{
						if (box->what != GlowWallBox)
							walls.push_back(*box);
						sides.clear();
					}
				});
				continue;
			}
			ForEachRectangle(built.vertices, part, [&](const Rectangle& r) {
				const auto line = LineOf(r);
				const auto [foot, first] = feet.try_emplace(line, r.low);
				foot->second = std::min(foot->second, r.low);
				const auto [low, only] = lowest.try_emplace(squareOf((r.from[0] + r.to[0]) * 0.5f, (r.from[1] + r.to[1]) * 0.5f), r.low);
				low->second = std::min(low->second, r.low);
				if (!surface.light)
					return;
				GlowWall wall;
				std::copy_n(r.from, 2, wall.from);
				std::copy_n(r.to, 2, wall.to);
				wall.low = r.low;
				wall.high = r.high;
				for (std::size_t k = 0; k < 2; ++k)
				{
					wall.texel[k] = r.u[k] / surface.width;
					wall.texel[2 + k] = r.v[k] / surface.height;
				}
				// all one place of its texture, which building.lua picks for walls without windows
				if (std::abs(wall.texel[1] - wall.texel[0]) < 1e-3f || std::abs(wall.texel[3] - wall.texel[2]) < 1e-3f)
					return;
				wall.what = static_cast<std::uint32_t>(surface.light) | (surface.numbered ? r.colour >> 24 : 255u) << 8;
				walls.push_back(wall);
				lines.resize(walls.size());
				lines.back() = line;
			});
		}
		lines.resize(walls.size());
		for (std::size_t i = 0; i < walls.size(); ++i)
		{
			auto& wall = walls[i];
			if (wall.what & GlowWallBox)
				continue;
			wall.foot = feet[lines[i]];
			const auto [x, y] = squareOf((wall.from[0] + wall.to[0]) * 0.5f, (wall.from[1] + wall.to[1]) * 0.5f);
			float ground = wall.foot;
			for (int k = 0; k < 9; ++k)
			{
				if (const auto near = lowest.find({x + k % 3 - 1, y + k / 3 - 1}); near != lowest.end())
					ground = std::min(ground, near->second);
			}
			if (wall.foot - ground > GroundFloor)
				wall.foot = ground;
		}
		return walls;
	}
}
