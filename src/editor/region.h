#pragma once

#include "gmx/math/matrix.h"
#include "gmx/math/vector.h"

#include <array>
#include <cmath>
#include <limits>
#include <span>
#include <vector>

namespace gmx::editor
{
	struct Box
	{
		static constexpr double Infinity = std::numeric_limits<double>::infinity();

		math::Vector3d low{Infinity, Infinity, Infinity};
		math::Vector3d high{-Infinity, -Infinity, -Infinity};

		bool Empty() const { return !(low.x <= high.x && low.y <= high.y && low.z <= high.z); }
		/// Whether its numbers can be worked with
		bool Finite() const { return !Empty() && std::isfinite(low.x + low.y + low.z) && std::isfinite(high.x + high.y + high.z); }

		void Add(const math::Vector3d& point)
		{
			low = {point.x < low.x ? point.x : low.x, point.y < low.y ? point.y : low.y, point.z < low.z ? point.z : low.z};
			high = {point.x > high.x ? point.x : high.x, point.y > high.y ? point.y : high.y, point.z > high.z ? point.z : high.z};
		}
		void Add(const Box& box)
		{
			low = {box.low.x < low.x ? box.low.x : low.x, box.low.y < low.y ? box.low.y : low.y, box.low.z < low.z ? box.low.z : low.z};
			high = {box.high.x > high.x ? box.high.x : high.x, box.high.y > high.y ? box.high.y : high.y, box.high.z > high.z ? box.high.z : high.z};
		}

		bool Touches(const Box& box) const
		{
			return low.x <= box.high.x && box.low.x <= high.x && low.y <= box.high.y && box.low.y <= high.y && low.z <= box.high.z && box.low.z <= high.z;
		}
		bool Contains(const Box& box) const
		{
			return low.x <= box.low.x && box.high.x <= high.x && low.y <= box.low.y && box.high.y <= high.y && low.z <= box.low.z && box.high.z <= high.z;
		}
		bool Contains(const math::Vector3d& point) const { return Contains(Box{point, point}); }

		math::Vector3d Centre() const { return low + (high - low) * 0.5; }
		math::Vector3d Size() const { return high - low; }
		/// Half its surface
		double Area() const
		{
			auto size = Size();
			return size.x * size.y + size.y * size.z + size.z * size.x;
		}
		math::Vector3d Corner(int i) const { return {i & 1 ? high.x : low.x, i & 2 ? high.y : low.y, i & 4 ? high.z : low.z}; }
		double DistanceSqr(const math::Vector3d& point) const;

		bool operator==(const Box&) const = default;
	};

	/// Places on it are from + along * t, t from 0 to most
	struct Ray
	{
		math::Vector3d from;
		/// Any length
		math::Vector3d along;
		double most = Box::Infinity;

		math::Vector3d At(double t) const { return from + along * t; }
	};

	/// Where a ray goes into a box and out of it. False when it misses
	bool Cross(const Box& box, const Ray& ray, double& enter, double& leave);

	/// In front of it is where normal . point is over distance, as in Source
	struct Plane
	{
		math::Vector3d normal;
		double distance = 0.0;

		double Above(const math::Vector3d& point) const { return math::Dot(normal, point) - distance; }
	};

	enum class Side
	{
		Out,
		Touches,
		In,
	};

	/// What's in front of all of some planes: a frustum, a box or any other convex shape, open ones too
	class Region
	{
	public:
		explicit Region(std::vector<Plane> planes);
		explicit Region(const Box& box);
		/// Between four rays around it in order, as from the corners of a rectangle on screen, up to a distance in lengths
		/// of the rays
		explicit Region(const std::array<Ray, 4>& corners, double far = Box::Infinity);

		const std::vector<Plane>& Planes() const { return planes_; }
		/// Around it, a little loose. Empty when nothing is in front of all the planes
		const Box& Bounds() const { return bounds_; }

		bool Contains(const math::Vector3d& point) const;
		bool Touches(const math::Vector3d& a, const math::Vector3d& b) const;
		/// A flat convex polygon
		bool Touches(std::span<const math::Vector3d> polygon) const;
		/// The part of a flat convex polygon that's in it
		std::vector<math::Vector3d> Clip(std::span<const math::Vector3d> polygon) const;
		/// A box, turned and scaled when there's a matrix
		Side Against(const Box& box) const;
		Side Against(const Box& box, const math::Matrix3x4d& matrix) const;
		/// Quicker than Against: a box near one of its corners may count as touching when it's just outside
		Side Roughly(const Box& box) const;

		/// The same region in the space the matrix goes from. inverse is the matrix's
		Region Into(const math::Matrix3x4d& matrix, const math::Matrix3x4d& inverse) const;

	private:
		Region() = default;

		void Measure();

		std::vector<Plane> planes_;
		std::vector<math::Vector3d> corners_;
		Box bounds_;
	};
}
