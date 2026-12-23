#pragma once

#include "dvector.h"
#include "hammer/curvegeometry.h"
#include "recipe/sandbox.h"

#include <cstdint>
#include <memory>
#include <vector>

/// Curves with Junctions on, for recipes to work on
class TestRoads
{
public:
	/// walks: 1 for a sidewalk on its left, 2 on its right, 3 both. Its settings
	curvegeometry::Settings& Add(const std::vector<DVector>& points, double width = 400.0, int walks = 3)
	{
		auto road = std::make_unique<Road>();
		road->profile.materials = {"", "walk"};
		auto part = [&](double x0, double x1, double y0, double y1, std::uint32_t material) {
			hammermesh::Spline spline = {};
			spline.pointFirst = static_cast<std::uint32_t>(road->profile.points.size());
			spline.pointCount = 4;
			spline.type = hammermesh::PolySpline;
			spline.flags = hammermesh::SplineCyclic;
			spline.material = material;
			spline.resolution = 12;
			road->profile.splines.push_back(spline);
			for (const auto& [x, y] : {std::pair{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}})
				road->profile.points.push_back(PointAt(DVector(x, y, 0.0)));
		};
		const double half = width * 0.5;
		part(-half, half, -16.0, 0.0, 0);
		if (walks & 1)
			part(-half - 100.0, -half, -16.0, 8.0, 1);
		if (walks & 2)
			part(half, half + 100.0, -16.0, 8.0, 1);

		road->line.materials = {"road"};
		for (const DVector& p : points)
			road->line.points.push_back(PointAt(p));
		hammermesh::Spline spline = {};
		spline.pointCount = static_cast<std::uint32_t>(points.size());
		spline.type = hammermesh::PolySpline;
		spline.resolution = 12;
		road->line.splines = {spline};
		road->settings.nTwistMode = curvegeometry::TwistZUp;
		road->settings.nBevelMode = curvegeometry::BevelObject;
		road->settings.nBevelObject = 1;
		road->settings.bFillCaps = true;
		road->settings.bJunctions = true;
		curves.push_back({&road->line, &road->settings, &road->profile});
		roads_.push_back(std::move(road));
		return roads_.back()->settings;
	}

	std::vector<curvegeometry::JoinCurve> curves;

private:
	struct Road
	{
		hammermesh::CurveData line, profile;
		curvegeometry::Settings settings;
	};

	static hammermesh::CurvePoint PointAt(const DVector& p)
	{
		hammermesh::CurvePoint point = {};
		for (int axis = 0; axis < 3; ++axis)
			point.position[axis] = point.handles[0][axis] = point.handles[1][axis] = p[axis];
		point.radius = 1.0f;
		return point;
	}

	std::vector<std::unique_ptr<Road>> roads_;
};
