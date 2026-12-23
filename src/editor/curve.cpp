#include "editor/curve.h"

#include <algorithm>
#include <cstring>

namespace gmx::editor
{
	hammermesh::CurvePoint PlainPoint(const hammermesh::Double3& place)
	{
		hammermesh::CurvePoint point{};
		for (auto* at : {point.position, point.handles[0], point.handles[1]})
		{
			at[0] = place.x;
			at[1] = place.y;
			at[2] = place.z;
		}
		point.radius = 1.0f;
		return point;
	}

	CurvePoints::CurvePoints(std::vector<hammermesh::CurvePoint> points)
	{
		const bool plain = std::ranges::all_of(points, [](const hammermesh::CurvePoint& point) {
			const auto same = PlainPoint({point.position[0], point.position[1], point.position[2]});
			return !std::memcmp(&point, &same, sizeof(point));
		});
		if (!plain)
		{
			points.shrink_to_fit();
			whole_ = std::move(points);
			return;
		}
		places_.reserve(points.size());
		for (const auto& point : points)
			places_.push_back({point.position[0], point.position[1], point.position[2]});
	}

	std::vector<hammermesh::CurvePoint> CurvePoints::ToVector() const
	{
		if (!whole_.empty())
			return whole_;
		std::vector<hammermesh::CurvePoint> points;
		points.reserve(places_.size());
		for (const auto& place : places_)
			points.push_back(PlainPoint(place));
		return points;
	}

	Curve::Curve(hammermesh::CurveData data) : materials(data.materials.begin(), data.materials.end()), splines(std::move(data.splines)), points(std::move(data.points))
	{
	}

	hammermesh::CurveData Curve::Data() const
	{
		return {{materials.begin(), materials.end()}, splines, points.ToVector()};
	}
}
