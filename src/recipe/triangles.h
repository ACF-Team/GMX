#pragma once

#include "recipe/budget.h"

#include "clipper2/clipper.h"

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <utility>
#include <vector>

// Flat shapes as triangles

namespace gmx::recipe
{
	using Triangle = std::array<Clipper2Lib::Point64, 3>;
	using Triangles = std::vector<Triangle>;
	using PointKey = std::pair<std::int64_t, std::int64_t>;

	inline PointKey KeyOf(const Clipper2Lib::Point64& p) { return {p.x, p.y}; }

	/// Twice the area of a, b, c. Over 0 when they go anticlockwise
	inline std::int64_t Turn(const Clipper2Lib::Point64& a, const Clipper2Lib::Point64& b, const Clipper2Lib::Point64& c)
	{
		return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
	}

	/// How many pieces an outside edge goes in
	using PiecesOf = std::function<double(const Clipper2Lib::Point64&, const Clipper2Lib::Point64&)>;

	/// Anticlockwise triangles over rings that go anticlockwise and holes that go clockwise. False when they don't cover it
	bool Triangulate(const Clipper2Lib::Paths64& rings, const PiecesOf& piecesOf, Budget& budget, Triangles& out);

	/// Puts points inside where the surface between the corners is more than off from their heights
	/// heights: of the corners there are. Those put in are added
	void AddPoints(Triangles& triangles, const std::vector<std::pair<Clipper2Lib::Point64, double>>& points, std::map<PointKey, double>& heights,
		double off, const Budget& budget);
}
