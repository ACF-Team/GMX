#include "editor/region.h"

#include "gmx/math/transform.h"

#include <algorithm>

namespace gmx::editor
{
	namespace
	{
		using math::Vector3d;

		// past any map, for regions that go on forever
		constexpr double Far = double(1ull << 40);

		double Largest(const Vector3d& v)
		{
			return std::max({std::abs(v.x), std::abs(v.y), std::abs(v.z)});
		}

		// each side's corners in order around it
		constexpr int BoxSides[6][4] = {{0, 2, 6, 4}, {1, 5, 7, 3}, {0, 4, 5, 1}, {2, 3, 7, 6}, {0, 1, 3, 2}, {4, 6, 7, 5}};

		// how far behind a plane a cut point may land from rounding
		double Slack(const Plane& plane, const Vector3d& point)
		{
			return 1e-14 * (Largest(point) + std::abs(plane.distance));
		}
	}

	double Box::DistanceSqr(const Vector3d& point) const
	{
		Vector3d off{std::max({low.x - point.x, point.x - high.x, 0.0}), std::max({low.y - point.y, point.y - high.y, 0.0}),
			std::max({low.z - point.z, point.z - high.z, 0.0})};
		return math::LengthSqr(off);
	}

	bool Cross(const Box& box, const Ray& ray, double& enter, double& leave)
	{
		enter = 0.0;
		leave = ray.most;
		for (int i = 0; i < 3; ++i)
		{
			if (ray.along[i] == 0.0)
			{
				if (!(ray.from[i] >= box.low[i] && ray.from[i] <= box.high[i]))
					return false;
				continue;
			}
			double a = (box.low[i] - ray.from[i]) / ray.along[i];
			double b = (box.high[i] - ray.from[i]) / ray.along[i];
			if (a > b)
				std::swap(a, b);
			enter = std::max(enter, a);
			leave = std::min(leave, b);
		}
		return enter <= leave && !box.Empty();
	}

	Region::Region(std::vector<Plane> planes) : planes_(std::move(planes))
	{
		bool none = false;
		std::erase_if(planes_, [&](Plane& plane) {
			double length = math::Length(plane.normal);
			if (length > 0.0)
			{
				plane.normal /= length;
				plane.distance /= length;
				return false;
			}
			// everything's in front of it, or nothing
			none |= !(plane.distance <= 0.0);
			return true;
		});
		if (!none)
			Measure();
	}

	Region::Region(const Box& box) : bounds_(box)
	{
		planes_ = {{{1, 0, 0}, box.low.x}, {{-1, 0, 0}, -box.high.x}, {{0, 1, 0}, box.low.y}, {{0, -1, 0}, -box.high.y}, {{0, 0, 1}, box.low.z},
			{{0, 0, -1}, -box.high.z}};
		if (box.Empty())
			return;
		for (int i = 0; i < 8; ++i)
			corners_.push_back(box.Corner(i));
	}

	Region::Region(const std::array<Ray, 4>& corners, double far)
	{
		std::vector<Plane> planes;
		Vector3d ahead;
		for (std::size_t i = 0; i < 4; ++i)
		{
			const auto &a = corners[i], &b = corners[(i + 1) % 4], &across = corners[(i + 2) % 4];
			Plane plane{math::Normalized(math::Cross(math::Normalized(a.along), b.At(1.0) - a.from))};
			if (math::LengthSqr(plane.normal) == 0.0)
				return;
			plane.distance = math::Dot(plane.normal, a.from);
			if (plane.Above(across.At(1.0)) < 0.0)
				plane = {-plane.normal, -plane.distance};
			planes.push_back(plane);
			ahead += math::Normalized(a.along);
		}
		math::Normalize(ahead);
		double nearest = Box::Infinity, farthest = -Box::Infinity;
		for (const auto& ray : corners)
		{
			nearest = std::min(nearest, math::Dot(ahead, ray.from));
			if (far < Box::Infinity)
				farthest = std::max(farthest, math::Dot(ahead, ray.At(far)));
		}
		planes.push_back({ahead, nearest});
		if (far < Box::Infinity)
			planes.push_back({-ahead, -farthest});
		*this = Region(std::move(planes));
	}

	void Region::Measure()
	{
		auto planes = planes_;
		for (int i = 0; i < 3; ++i)
		{
			Vector3d normal;
			normal[i] = 1.0;
			planes.push_back({normal, -Far});
			planes.push_back({-normal, -Far});
		}
		double farthest = 0.0;
		for (const auto& plane : planes_)
			farthest = std::max(farthest, std::abs(plane.distance));
		// where each three planes meet, when that's in front of the others
		double best = Box::Infinity;
		for (std::size_t i = 0; i < planes.size(); ++i)
		{
			for (std::size_t j = i + 1; j < planes.size(); ++j)
			{
				auto line = math::Cross(planes[i].normal, planes[j].normal);
				for (std::size_t k = j + 1; k < planes.size(); ++k)
				{
					double turn = math::Dot(line, planes[k].normal);
					if (std::abs(turn) < 1e-14)
						continue;
					auto corner = (math::Cross(planes[j].normal, planes[k].normal) * planes[i].distance +
									  math::Cross(planes[k].normal, planes[i].normal) * planes[j].distance + line * planes[k].distance) /
						turn;
					double loose = 4e-15 * (Largest(corner) + farthest) / std::abs(turn);
					if (!std::ranges::all_of(planes, [&](const Plane& plane) { return plane.Above(corner) >= -loose; }))
						continue;
					bounds_.Add(corner - Vector3d{loose, loose, loose});
					bounds_.Add(corner + Vector3d{loose, loose, loose});
					corners_.push_back(corner);
					if (loose < best)
					{
						best = loose;
						std::swap(corners_.front(), corners_.back());
					}
				}
			}
		}
	}

	bool Region::Contains(const Vector3d& point) const
	{
		return !bounds_.Empty() && std::ranges::all_of(planes_, [&](const Plane& plane) { return plane.Above(point) >= 0.0; });
	}

	bool Region::Touches(const Vector3d& a, const Vector3d& b) const
	{
		if (bounds_.Empty())
			return false;
		double from = 0.0, to = 1.0;
		for (const auto& plane : planes_)
		{
			double above = plane.Above(a), end = plane.Above(b);
			if (above < 0.0 && end < 0.0)
				return false;
			if (above < 0.0)
				from = std::max(from, above / (above - end));
			else if (end < 0.0)
				to = std::min(to, above / (above - end));
		}
		return from <= to;
	}

	std::vector<Vector3d> Region::Clip(std::span<const Vector3d> polygon) const
	{
		if (bounds_.Empty())
			return {};
		std::vector<Vector3d> points(polygon.begin(), polygon.end()), left;
		for (const auto& plane : planes_)
		{
			left.clear();
			for (std::size_t i = 0; i < points.size(); ++i)
			{
				const auto &a = points[i], &b = points[(i + 1) % points.size()];
				double here = plane.Above(a), there = plane.Above(b);
				bool in = here >= -Slack(plane, a), next = there >= -Slack(plane, b);
				if (in)
					left.push_back(a);
				if (in != next)
					left.push_back(here == there ? a : a + (b - a) * std::clamp(here / (here - there), 0.0, 1.0));
			}
			points.swap(left);
			if (points.empty())
				break;
		}
		return points;
	}

	bool Region::Touches(std::span<const Vector3d> polygon) const
	{
		if (bounds_.Empty() || polygon.empty())
			return false;
		// most are decided by their corners
		for (const auto& plane : planes_)
		{
			if (std::ranges::all_of(polygon, [&](const Vector3d& point) { return plane.Above(point) < 0.0; }))
				return false;
		}
		if (std::ranges::any_of(polygon, [&](const Vector3d& point) { return Contains(point); }))
			return true;
		return polygon.size() > 1 && !Clip(polygon).empty();
	}

	Side Region::Roughly(const Box& box) const
	{
		if (box.Empty() || !bounds_.Touches(box))
			return Side::Out;
		bool in = true;
		for (const auto& plane : planes_)
		{
			const auto& n = plane.normal;
			Vector3d nearest{n.x > 0.0 ? box.high.x : box.low.x, n.y > 0.0 ? box.high.y : box.low.y, n.z > 0.0 ? box.high.z : box.low.z};
			if (plane.Above(nearest) < 0.0)
				return Side::Out;
			Vector3d farthest{n.x > 0.0 ? box.low.x : box.high.x, n.y > 0.0 ? box.low.y : box.high.y, n.z > 0.0 ? box.low.z : box.high.z};
			in &= plane.Above(farthest) >= 0.0;
		}
		return in ? Side::In : Side::Touches;
	}

	Side Region::Against(const Box& box) const
	{
		return Against(box, math::Matrix3x4d::Identity());
	}

	Side Region::Against(const Box& box, const math::Matrix3x4d& matrix) const
	{
		if (box.Empty() || bounds_.Empty())
			return Side::Out;
		Vector3d corners[8];
		bool all = true;
		for (int i = 0; i < 8; ++i)
		{
			corners[i] = math::VectorTransform(box.Corner(i), matrix);
			all = all && Contains(corners[i]);
		}
		if (all)
			return Side::In;
		for (const auto& side : BoxSides)
		{
			const Vector3d quad[4] = {corners[side[0]], corners[side[1]], corners[side[2]], corners[side[3]]};
			if (Touches(quad))
				return Side::Touches;
		}
		// the region can be inside the box
		auto point = corners_.front() - matrix.Origin();
		for (int i = 0; i < 3; ++i)
		{
			auto axis = matrix.Column(i);
			double length = math::LengthSqr(axis), at = math::Dot(point, axis);
			if (!(at >= box.low[i] * length && at <= box.high[i] * length) || length == 0.0)
				return Side::Out;
		}
		return Side::Touches;
	}

	Region Region::Into(const math::Matrix3x4d& matrix, const math::Matrix3x4d& inverse) const
	{
		Region region;
		if (bounds_.Empty())
			return region;
		auto origin = matrix.Origin();
		for (const auto& plane : planes_)
		{
			Plane moved{math::VectorIRotate(plane.normal, matrix), plane.distance - math::Dot(plane.normal, origin)};
			double length = math::Length(moved.normal);
			// a flat object, all of it on one side
			if (length <= 1e-12)
			{
				if (moved.distance > 0.0)
					return Region();
				continue;
			}
			region.planes_.push_back({moved.normal / length, moved.distance / length});
		}
		for (const auto& corner : corners_)
		{
			auto moved = math::VectorRotate(corner - origin, inverse);
			double loose = 1e-9 * (Largest(moved) + Largest(corner - origin) * std::max({Largest(inverse.Column(0)), Largest(inverse.Column(1)), Largest(inverse.Column(2))}));
			region.corners_.push_back(moved);
			region.bounds_.Add(moved - Vector3d{loose, loose, loose});
			region.bounds_.Add(moved + Vector3d{loose, loose, loose});
		}
		return region;
	}
}
