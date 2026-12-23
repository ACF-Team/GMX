#pragma once

#include "editor/object.h"
#include "gmx/math/matrix.h"
#include "gmx/math/vector.h"

#include <array>

namespace gmx::editor
{
	/// Three directions at right angles, each a unit long
	using AxisSet = std::array<math::Vector3d, 3>;
	inline constexpr AxisSet WorldAxes{math::Vector3d{1, 0, 0}, math::Vector3d{0, 1, 0}, math::Vector3d{0, 0, 1}};

	/// Turns, scales and moves points around one of them. What it leaves alone stays exactly as it was
	struct Affine
	{
		/// Its origin isn't used
		math::Matrix3x4d turn = math::Matrix3x4d::Identity();
		math::Vector3d pivot;
		math::Vector3d by;

		math::Vector3d Of(const math::Vector3d& point) const;
		math::Matrix3x4d Matrix() const;
		bool Turns() const { return turn != math::Matrix3x4d::Identity(); }
		bool Mirrors() const;
	};

	/// How something's moved, turned or scaled in the world
	class Motion
	{
	public:
		static Motion Move(const math::Vector3d& by);
		static Motion Turn(const math::Vector3d& pivot, const math::Vector3d& axis, double degrees);
		static Motion Scale(const math::Vector3d& pivot, const AxisSet& axes, const math::Vector3d& factors);

		/// Part of the way, 1 for all
		Affine At(double part = 1.0) const;
		/// Whether nothing moves
		bool Still() const;
		/// Whether an object turned like this comes out as At() has it: scaling along other axes than its own would skew it
		bool Keeps(const Placement& placement) const;
		/// scales is whether it can be another size. A mirrored one that can't faces the other way
		Placement Of(const Placement& placement, bool scales) const;

	private:
		math::Vector3d pivot_;
		math::Vector3d by_;
		math::Vector3d axis_;
		double degrees_ = 0.0;
		AxisSet axes_ = WorldAxes;
		math::Vector3d factors_{1.0, 1.0, 1.0};
	};

	/// Where something is once a matrix that only turns, or scales it along its own axes, has moved it
	Placement Carried(const Placement& placement, const math::Matrix3x4d& by, bool scales);

	/// The same in a space whose matrix has inverse as its inverse
	Affine Into(const Affine& motion, const math::Matrix3x4d& matrix, const math::Matrix3x4d& inverse);
	/// Of any matrix that has one, scaled and skewed ones too. False when it's flat
	bool Invert(const math::Matrix3x4d& matrix, math::Matrix3x4d& inverse);
}
