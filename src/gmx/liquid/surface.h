#pragma once

#include "recipe/liquid.h"

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <utility>
#include <vector>

// Liquids whose surface isn't level or that flow, by where they are. As recipes make them, square by square

namespace gmx::liquid
{
	struct Box
	{
		double min[3], max[3];
	};

	/// What there is at a place
	struct Place
	{
		double surface;
		/// How far down from there it goes
		double depth;
		/// Units a second, along the surface seen from above
		double flow[2];
		/// How the surface rises along x and y
		double slope[2];
		/// Of Level::liquidBodies
		std::uint32_t body;
		/// The other it runs into there or comes out of, how much of that one it is and how that rises along x and y
		std::uint32_t other = recipe::NoLiquid;
		double share = 0.0;
		double shareSlope[2]{};
	};

	/// A square's
	class Surface
	{
	public:
		/// corner: where its corners' places are from, in the world
		Surface(const std::array<double, 3>& corner, recipe::LiquidSurface made);

		const std::array<double, 3>& Corner() const { return corner_; }
		const recipe::LiquidSurface& Made() const { return made_; }
		/// Of its surface and what's under it, in the world
		const Box& Bounds() const { return bounds_; }
		/// What it's drawn as further off, without anything to ask it
		recipe::LiquidSurface far;

		/// Its triangles whose own boxes reach into a stretch of the world seen from above, in order
		void Near(double x0, double y0, double x1, double y1, std::vector<std::uint32_t>& triangles) const;
		/// Each surface there is over or under a place
		template <class Fn>
		void Each(double x, double y, Fn&& fn) const
		{
			if (triangles_.empty() || !(x >= bounds_.min[0] && x <= bounds_.max[0] && y >= bounds_.min[1] && y <= bounds_.max[1]))
				return;
			const auto cell = static_cast<std::size_t>(CellOf(y, 1) * Across + CellOf(x, 0));
			for (auto i = first_[cell]; i < first_[cell + 1]; ++i)
			{
				if (Place place; On(triangles_[i], x, y, place))
					fn(place);
			}
		}
		/// The one that's nearest to z, false without any. body: only that one's
		bool At(double x, double y, double z, Place& place, std::uint32_t body = recipe::NoLiquid) const;
		std::size_t Bytes() const;

	private:
		std::array<double, 3> corner_;
		recipe::LiquidSurface made_;
		Box bounds_{};
		/// Even squares over it, and the triangles in each: triangles_ from first_[n] to first_[n + 1]
		static constexpr int Across = 32;
		double cell_[2]{};
		std::vector<std::uint32_t> first_, triangles_;
		int CellOf(double at, int axis) const;
		bool On(std::uint32_t triangle, double x, double y, Place& place) const;
	};

	class Surfaces
	{
	public:
		/// index: the square's own
		void Add(std::int32_t x, std::int32_t y, std::shared_ptr<const Surface> surface);
		bool Empty() const { return all_.empty(); }
		const std::vector<std::shared_ptr<const Surface>>& All() const { return all_; }
		/// Whether any reaches into it
		bool Any(const Box& box) const;
		/// Those that reach into it
		void Near(const Box& box, const std::function<void(const Surface&)>& each) const;
		/// Of all of them, the surface nearest to z
		bool At(double x, double y, double z, Place& place) const;
		std::size_t Bytes() const;

		/// A square's
		static constexpr double Size = 16384.0;

	private:
		std::vector<std::shared_ptr<const Surface>> all_;
		std::multimap<std::pair<std::int32_t, std::int32_t>, std::uint32_t> squares_;
		/// The furthest one reaches past its square
		double past_ = 0.0;
	};
}
