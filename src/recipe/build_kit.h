#pragma once

#include "recipe/kit.h"
#include "recipe/liquid.h"

#include "gmxsweep.h"

#include <cstdint>
#include <span>
#include <utility>
#include <vector>

namespace gmx::recipe
{
	/// The steps of the half that builds: general things done to whole lists of outlines, and the triangles of it all
	class BuildKit : public Kit
	{
	public:
		/// By number, as lua/build.lua calls them
		enum class Step : int
		{
			Edges,
			Offset,
			Rectangles,
			Lowest,
			Under,
			Faces,
			Smooth,
			Mesh,
			LiquidAreas,
			LiquidSurface,
			LiquidDrops,
		};

		BuildKit(std::int64_t bytes, std::uint32_t materials) : Kit(bytes, 1), materials_(materials) {}

		/// Where triangles go, when it's made for a square
		gmxsweep::Cell* mesh = nullptr;
		/// Whether any of them can be solid
		bool solid = false;
		/// Where liquids go, when it's made for the whole map
		Liquids* liquids = nullptr;
		/// Where a square's go. mesh and it can be without the other: what's for the one that's missing is let go
		LiquidSurface* surface = nullptr;

	protected:
		std::uint32_t DoStep(int step, const double* numbers, List* const* given) override;

	private:
		struct Point
		{
			double x, y;
		};
		/// Corners of the same group one after another: an outline each, anticlockwise
		struct Outline
		{
			double group;
			std::uint32_t first, count;
		};
		/// x * x + y * y + c
		struct Plane
		{
			double x, y, c;
			double At(const Point& p) const { return x * p.x + y * p.y + c; }
		};
		struct Planes
		{
			std::vector<Plane> all;
			/// By group: from first[g] to first[g + 1]
			std::vector<std::uint32_t> first;
			std::span<const Plane> Of(double group) const;
		};

		/// False with error set when a number can't be
		bool OutlinesOf(const List& corners, std::vector<Point>& points, std::vector<Outline>& outlines);
		bool PlanesOf(const List& in, Planes& planes);
		double* Add(List& list);

		std::uint32_t Edges(const List& corners, List& out);
		std::uint32_t Offset(const List& corners, const List& by, List& out);
		std::uint32_t Rectangles(const List& corners, List& out);
		std::uint32_t Lowest(const List& corners, const List& planes, List& out);
		std::uint32_t Under(const List& corners, const List& beside, const List& planes, List& out);
		std::uint32_t Faces(const List& faces, const List& corners);
		std::uint32_t Smooth(List& vertices, const List& triangles);
		std::uint32_t Mesh(const List& vertices, const List& triangles);
		std::uint32_t LiquidAreas(const List& bodies, const List& rings, const List& corners);
		std::uint32_t LiquidSurfaceOf(const List& corners, const List& triangles);
		std::uint32_t LiquidDrops(const List& drops, const List& points);
		bool VertexOf(const double* place, std::uint32_t normal, const double* texel, gmxsweep::Vertex& vertex);
		bool NormalOf(const double* normal, std::uint32_t& packed);

		std::uint32_t materials_;
		std::vector<Point> points_, others_;
		std::vector<Outline> outlines_, otherOutlines_;
		std::vector<std::uint32_t> left_;
		/// Smooth's: a way vertices of a place face
		struct Facing
		{
			double first[3], sum[3];
			std::uint32_t next;
		};
		std::vector<double> directions_;
		std::vector<std::pair<std::uint32_t, std::uint32_t>> places_;
		std::vector<Facing> facings_;
		Planes planes_;
	};
}
