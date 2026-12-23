#pragma once

#include "editor_qt/logic/operation.h"
#include "editor_qt/logic/typed_numbers.h"

#include "gmx/math/vector.h"

#include <array>
#include <optional>

namespace gmx::editor
{
	/// Which way something is moved, turned or scaled: anywhere, along an axis, or across one
	struct AxisLock
	{
		enum class Kind
		{
			None,
			Axis,
			Plane,
		};
		Kind kind = Kind::None;
		int axis = 0;
		/// The axes are the object's own
		bool local = false;

		/// X, Y and Z, with Shift for a plane. The same again goes to its own axes, then off. False for another key
		bool Take(const Key& key);
		bool Free(int which) const { return kind == Kind::None || (kind == Kind::Axis) == (which == axis); }
	};

	/// Moves what's selected, objects or parts of a mesh
	class MoveOperation : public Operation
	{
	public:
		MoveOperation() = default;
		MoveOperation(const math::Vector3d& by, bool local) : by_(by) { lock_.local = local; }

		std::string Name() const override { return "Move"; }
		void Do(Stage& stage, bool last) override;
		bool Begin(const Editor& editor, const Pointer& at, bool drag) override;
		Step On(const Editor& editor, const OperationInput& input) override;
		std::string Status(const Editor& editor) const override;
		void Draw(const Editor& editor, const ViewState& view, const MarkColors& colors, ViewShapes& shapes) const override;
		std::vector<PropertyRow> Settings(const Editor& editor, Changed changed) override;

		const math::Vector3d& By() const { return by_; }
		/// By in the world
		math::Vector3d World() const;
		/// By is along these from here on, until a key for an axis goes to the world's
		void SetAxes(const std::array<math::Vector3d, 3>& axes, const math::Vector3d& pivot);
		AxisLock& Lock() { return lock_; }

	private:
		static constexpr std::array<math::Vector3d, 3> World3{math::Vector3d{1, 0, 0}, math::Vector3d{0, 1, 0}, math::Vector3d{0, 0, 1}};

		void Follow(const Editor& editor, const Pointer& at);
		/// A typed number for each free axis
		void CountTyped() { typed_.SetCount(lock_.kind == AxisLock::Kind::Axis ? 1 : lock_.kind == AxisLock::Kind::Plane ? 2 : 3); }
		const std::array<math::Vector3d, 3>& Axes() const { return lock_.local ? own_ : axes_; }
		bool Along() const { return lock_.local || given_; }

		/// Along the lock's axes
		math::Vector3d by_;
		AxisLock lock_;
		TypedNumbers typed_{3};
		/// The active object's
		std::array<math::Vector3d, 3> own_ = World3;
		/// The world's, or those it was given
		std::array<math::Vector3d, 3> axes_ = World3;
		bool given_ = false;
		math::Vector3d pivot_;
		/// What lands on the grid
		math::Vector3d snapped_;
		Pointer from_;
		/// Slower with Shift, so not always where the mouse is
		double x_ = 0.0;
		double y_ = 0.0;
		Pointer last_;
		bool drag_ = false;
	};
}
