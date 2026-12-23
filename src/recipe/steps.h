#pragma once

#include "recipe/curves.h"
#include "recipe/kit.h"
#include "recipe/sandbox.h"
#include "recipe/triangles.h"

#include <memory>
#include <string>
#include <vector>

// What recipes are made of: general things done to whole lists, flat shapes and roads at once. None of them knows what
// a recipe makes. What a script hands over is checked here

namespace gmx::recipe
{
	/// Shape units a world unit. Shapes hold whole numbers
	inline constexpr double Fine = 1024.0;

	/// Flat pieces with holes, from a corner of their own so their numbers stay small
	struct Shape
	{
		Clipper2Lib::Point64 at{0, 0};
		Clipper2Lib::Paths64 paths;

		bool Empty() const { return paths.empty(); }
		double X(const Clipper2Lib::Point64& p) const { return static_cast<double>(p.x + at.x) / Fine; }
		double Y(const Clipper2Lib::Point64& p) const { return static_cast<double>(p.y + at.y) / Fine; }
	};

	/// A shape a group
	using Shapes = std::vector<Shape>;

	/// By number, as lua/decide.lua calls them
	enum class Step : int
	{
		// shapes
		Strips,
		Rings,
		Join,
		Cut,
		Common,
		Round,
		Simple,
		Corners,
		Edges,
		Outside,
		Inside,
		Triangles,
		// roads
		Meets,
		Near,
		Along,
		Rows,
		Lengths,
		Middles,
		Profile,
		// lists
		Heights,
		Pairs,
		// what comes of it
		Surfaces,
		Cuts,
		Gaps,
		Ends,
		Count
	};

	/// A curve's cuts, gaps and surfaces in order, those that touch as one
	void Tidy(curvegeometry::CurveJoins& curve);

	/// One recipe's run: what it works on, what it holds and what it made
	class Run : public Kit
	{
	public:
		/// only: null for the whole map. threads: as Budget's
		Run(const std::vector<curvegeometry::JoinCurve>& curves, std::int64_t bytes, const Square* only = nullptr, unsigned threads = 0);

		void DropShape(std::uint32_t shape) override { dropped_.push_back(shape); }
		void LetGo() override;

		/// What it made of the curves, by curve
		std::vector<curvegeometry::CurveJoins> Finish();

		Roads roads;
		std::vector<Setting> settings;
		/// What comes before its settings' names in a curve's keys, "junctions."
		std::string prefix;

	private:
		std::uint32_t DoStep(int step, const double* numbers, List* const* given) override;
		// shape_steps.cpp
		std::uint32_t Strips(const List& in, bool rounded);
		std::uint32_t Rings(const List& in);
		std::uint32_t Combine(Step step, double a, double b);
		std::uint32_t Round(double shape, double radius, const List* radii);
		std::uint32_t Simple(double shape, double off);
		std::uint32_t Edges(double shape, double longest, List& out, bool corners, const List* heights);
		std::uint32_t Sides(const List& lines, double shape, double off, List& out, bool inside);
		std::uint32_t Triangles(double shape, double longest, List& points, List& triangles, const List* heights, const List* inner);

		// road_steps.cpp
		std::uint32_t Meets(List& out, double apart);
		std::uint32_t Near(double shape, double reach, List& out);
		std::uint32_t Along(List& list);
		std::uint32_t Rows(List& list);
		std::uint32_t Lengths(double shape, const List& in, List& out);
		std::uint32_t Middles(const List& in, List& out);
		std::uint32_t Profile(List& out);

		// list_steps.cpp
		std::uint32_t Heights(List& points, const List& lines);
		std::uint32_t Pairs(const List& in, double reach, List& out);
		std::uint32_t Surfaces(const List& points, const List& triangles, const List& faces);
		std::uint32_t Cuts(const List& in);
		std::uint32_t Gaps(const List& in);
		std::uint32_t Ends(const List& in);

		/// fn(from, to) for what of a stretch of road is in the square
		template <class Fn>
		void Within(const Road& road, double from, double to, Fn&& fn) const;

		/// Null with error set when a number isn't a road's
		const Road* RoadOf(double number);
		const Shapes* ShapesOf(double number);
		std::uint32_t Keep(Shapes shapes);
		/// Every record's first number as a group. False when one isn't
		static bool GroupsOf(const List& in, std::size_t& count);
		/// Which records each group has: from first[g] to first[g + 1] in order
		struct ByGroup
		{
			std::vector<std::uint32_t> first, order;
		};
		static ByGroup Sorted(const List& in, std::size_t groups);
		/// Parts one after another into a list, wide numbers a record. A list with more fields has 0 in those
		std::uint32_t Gather(std::vector<Records>& parts, std::uint32_t wide, List& out);
		static double HeightAt(const List& lines, const ByGroup& groups, std::size_t group, double x, double y);

		struct HeldShapes
		{
			std::unique_ptr<Shapes> shapes;
			std::uint64_t bytes;
		};

		std::vector<HeldShapes> shapes_;
		std::vector<std::uint32_t> dropped_;
		std::vector<curvegeometry::CurveJoins> made_;
		const Square* only_;
	};
}
