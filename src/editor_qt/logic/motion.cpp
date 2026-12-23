#include "editor_qt/logic/motion.h"

#include "editor/bounds.h"
#include "gmx/math/transform.h"

#include <cmath>

namespace gmx::editor
{
	using math::Matrix3x4d;
	using math::Vector3d;

	namespace
	{
		Matrix3x4d Turned(const Vector3d& axis, double degrees)
		{
			const auto [sine, cosine] = SinCos(degrees);
			Matrix3x4d turn;
			for (int i = 0; i < 3; ++i)
			{
				const auto unit = WorldAxes[static_cast<std::size_t>(i)];
				turn.SetColumn(i, unit * cosine + Cross(axis, unit) * sine + axis * (Dot(axis, unit) * (1.0 - cosine)));
			}
			return turn;
		}

		Matrix3x4d Scaled(const AxisSet& axes, const Vector3d& factors)
		{
			// in the world's axes nothing gets rounded
			auto turn = Matrix3x4d::Identity();
			for (std::size_t k = 0; k < 3; ++k)
			{
				for (int row = 0; row < 3 && factors[k] != 1.0; ++row)
				{
					for (int column = 0; column < 3; ++column)
						turn.m[row][column] += (factors[k] - 1.0) * axes[k][static_cast<std::size_t>(row)] * axes[k][static_cast<std::size_t>(column)];
				}
			}
			return turn;
		}

		double Volume(const Matrix3x4d& matrix)
		{
			return Dot(Cross(matrix.Column(0), matrix.Column(1)), matrix.Column(2));
		}

		/// As near to the angles before as it can be written
		Vector3d AnglesLike(const Matrix3x4d& turned, const Vector3d& before)
		{
			auto angles = AnglesOf(turned);
			for (std::size_t i = 0; i < 3; ++i)
			{
				if (before[i] >= 180.0 && angles[i] < 0.0)
					angles[i] += 360.0;
			}
			return angles;
		}
	}

	Vector3d Affine::Of(const Vector3d& point) const
	{
		const auto from = point - pivot;
		return point + (VectorRotate(from, turn) - from) + by;
	}

	Matrix3x4d Affine::Matrix() const
	{
		auto matrix = turn;
		matrix.SetOrigin(Of({}));
		return matrix;
	}

	bool Affine::Mirrors() const
	{
		return Volume(turn) < 0.0;
	}

	Motion Motion::Move(const Vector3d& by)
	{
		Motion motion;
		motion.by_ = by;
		return motion;
	}

	Motion Motion::Turn(const Vector3d& pivot, const Vector3d& axis, double degrees)
	{
		Motion motion;
		motion.pivot_ = pivot;
		motion.axis_ = axis;
		motion.degrees_ = degrees;
		return motion;
	}

	Motion Motion::Scale(const Vector3d& pivot, const AxisSet& axes, const Vector3d& factors)
	{
		Motion motion;
		motion.pivot_ = pivot;
		// the same along each is so in any axes
		motion.axes_ = factors.x == factors.y && factors.y == factors.z ? WorldAxes : axes;
		motion.factors_ = factors;
		return motion;
	}

	Affine Motion::At(double part) const
	{
		Affine affine;
		affine.pivot = pivot_;
		affine.by = by_ * part;
		if (degrees_ != 0.0)
			affine.turn = Turned(axis_, degrees_ * part);
		else if (factors_ != Vector3d{1.0, 1.0, 1.0})
			affine.turn = Scaled(axes_, Vector3d{1.0, 1.0, 1.0} + (factors_ - Vector3d{1.0, 1.0, 1.0}) * part);
		return affine;
	}

	bool Motion::Still() const
	{
		return by_ == Vector3d{} && degrees_ == 0.0 && factors_ == Vector3d{1.0, 1.0, 1.0};
	}

	bool Motion::Keeps(const Placement& placement) const
	{
		if (factors_.x == factors_.y && factors_.y == factors_.z)
			return true;
		const auto turned = MatrixOf({{}, placement.angles, {1.0, 1.0, 1.0}});
		const auto scaled = Scaled(axes_, factors_);
		for (int i = 0; i < 3; ++i)
		{
			const auto axis = turned.Column(i), to = VectorRotate(axis, scaled);
			if (Length(Cross(axis, to)) > 1e-9 * (Length(to) + 1.0))
				return false;
		}
		return true;
	}

	Placement Motion::Of(const Placement& placement, bool scales) const
	{
		const auto affine = At();
		auto moved = placement;
		moved.origin = affine.Of(placement.origin);
		if (!affine.Turns())
			return moved;
		const auto turned = MatrixOf({{}, placement.angles, {1.0, 1.0, 1.0}});
		if (degrees_ != 0.0)
		{
			moved.angles = AnglesLike(math::ConcatTransforms(affine.turn, turned), placement.angles);
			return moved;
		}

		// mirrored first, then scaled
		const auto mirror = Scaled(axes_, {std::copysign(1.0, factors_.x), std::copysign(1.0, factors_.y), std::copysign(1.0, factors_.z)});
		auto to = math::ConcatTransforms(mirror, turned);
		Vector3d signs{1.0, 1.0, 1.0};
		const bool odd = Volume(mirror) < 0.0;
		if (!scales)
		{
			// front and top as in the mirror
			if (odd)
				to.SetColumn(1, -to.Column(1));
			if (mirror != Matrix3x4d::Identity())
				moved.angles = AnglesLike(to, placement.angles);
			return moved;
		}
		int least = 0;
		for (int i = 0; i < 3; ++i)
		{
			const auto k = static_cast<std::size_t>(i);
			const double same = Dot(to.Column(i), turned.Column(i));
			signs[k] = same < 0.0 ? -1.0 : 1.0;
			if (std::abs(same) < std::abs(Dot(to.Column(least), turned.Column(least))))
				least = i;
		}
		if ((signs.x * signs.y * signs.z < 0.0) != odd)
			signs[static_cast<std::size_t>(least)] *= -1.0;
		for (int i = 0; i < 3; ++i)
		{
			const auto k = static_cast<std::size_t>(i);
			moved.scale[k] *= signs[k] * Length(VectorRotate(turned.Column(i), affine.turn));
			to.SetColumn(i, to.Column(i) * signs[k]);
		}
		if (Distance(to.Column(0), turned.Column(0)) + Distance(to.Column(1), turned.Column(1)) + Distance(to.Column(2), turned.Column(2)) > 1e-9)
			moved.angles = AnglesLike(to, placement.angles);
		return moved;
	}

	Placement Carried(const Placement& placement, const Matrix3x4d& by, bool scales)
	{
		auto carried = placement;
		carried.origin = VectorTransform(placement.origin, by);
		auto turned = MatrixOf({{}, placement.angles, {1.0, 1.0, 1.0}});
		double changed = 0.0;
		for (int i = 0; i < 3; ++i)
		{
			const auto axis = turned.Column(i);
			auto to = VectorRotate(axis, by);
			const double size = Normalize(to);
			if (scales)
				carried.scale[static_cast<std::size_t>(i)] *= size;
			changed += Distance(axis, to);
			turned.SetColumn(i, to);
		}
		if (changed > 1e-9)
			carried.angles = AnglesLike(turned, placement.angles);
		return carried;
	}

	Affine Into(const Affine& motion, const Matrix3x4d& matrix, const Matrix3x4d& inverse)
	{
		Affine own;
		own.pivot = VectorTransform(motion.pivot, inverse);
		own.by = VectorRotate(motion.by, inverse);
		if (motion.Turns())
		{
			own.turn = math::ConcatTransforms(inverse, math::ConcatTransforms(motion.turn, matrix));
			own.turn.SetOrigin({});
		}
		return own;
	}

	bool Invert(const Matrix3x4d& matrix, Matrix3x4d& inverse)
	{
		const auto x = matrix.Column(0), y = matrix.Column(1), z = matrix.Column(2);
		const double volume = Volume(matrix);
		if (std::abs(volume) <= 1e-12 * Length(x) * Length(y) * Length(z) || volume == 0.0)
			return false;
		const Vector3d rows[3] = {Cross(y, z) / volume, Cross(z, x) / volume, Cross(x, y) / volume};
		const auto origin = matrix.Origin();
		for (int row = 0; row < 3; ++row)
		{
			for (int column = 0; column < 3; ++column)
				inverse.m[row][column] = rows[row][static_cast<std::size_t>(column)];
			inverse.m[row][3] = -Dot(rows[row], origin);
		}
		return true;
	}
}
