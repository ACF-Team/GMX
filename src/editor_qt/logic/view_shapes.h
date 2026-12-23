#pragma once

#include "editor_qt/logic/editor.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace gmx::editor
{
	/// Blue, green, red and alpha, a byte each
	using ShapeColor = std::uint32_t;

	struct ShapeLine
	{
		math::Vector3d from;
		math::Vector3d to;
		ShapeColor color = 0;
		/// In pixels
		float width = 1.0f;
	};

	/// Lines over a view's picture, in pixels from its middle, right and down positive
	struct FlatLine
	{
		struct Point
		{
			double x = 0.0;
			double y = 0.0;
		};
		std::vector<Point> points;
		ShapeColor color = 0;
		float width = 1.0f;
		/// Back to its start
		bool closed = false;
		bool dashed = false;
		/// Inside a closed one
		ShapeColor fill = 0;
	};
	struct FlatText
	{
		double x = 0.0;
		double y = 0.0;
		std::string text;
		/// In a dark box, its middle at the place
		bool boxed = false;
	};

	/// What marks are drawn in
	struct MarkColors
	{
		ShapeColor wire = 0;
		ShapeColor selected = 0;
		/// Edit Mode's
		ShapeColor edge = 0;
		ShapeColor vertex = 0;
		ShapeColor active = 0;
		/// A selected face's
		ShapeColor face = 0;
		ShapeColor axes[3] = {};

		bool operator==(const MarkColors&) const = default;
	};

	/// The box an object is shown as
	struct ShapeBox
	{
		math::Vector3d corners[8];
		math::Vector3d middle;
		/// Filled, else only its edges
		bool solid = false;
		bool selected = false;
		bool trigger = false;
		/// Something with no size of its own, as a point entity
		bool point = false;
	};

	/// Each edge's corners
	inline constexpr int BoxEdges[12][2] = {{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3}, {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
	inline constexpr int BoxFaces[6][4] = {{0, 1, 5, 4}, {2, 3, 7, 6}, {0, 2, 6, 4}, {1, 3, 7, 5}, {4, 5, 7, 6}, {0, 1, 3, 2}};
	/// Of a face, away from its box
	math::Vector3d OutOf(const ShapeBox& box, const int (&face)[4]);
	/// How light a face is, 1 for its own colour
	double LightOn(const math::Vector3d& out);

	struct GridColors
	{
		ShapeColor fine = 0;
		ShapeColor coarse = 0;
		ShapeColor axes[3] = {};
	};

	/// The grid a view shows and the axes on it. least is how near two lines come, in pixels
	std::vector<ShapeLine> GridOf(const Camera& camera, const ViewState& state, double grid, int width, int height, double least, const GridColors& colors);

	/// What's in a view, the far ones first. The smallest are left out when there are too many. With level only what the
	/// compiled map doesn't show: what's selected, and entities near the eye. drawn says what's shown in another way
	std::vector<ShapeBox> BoxesIn(const Editor& editor, const Camera& camera, Shading shading, int width, int height, bool level = false,
		const std::function<bool(const Object&)>& drawn = {});
}
