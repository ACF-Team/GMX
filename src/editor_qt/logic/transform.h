#pragma once

#include "editor_qt/logic/editor.h"
#include "editor_qt/logic/operation.h"
#include "editor_qt/logic/proportional.h"
#include "editor_qt/logic/transform_frame.h"
#include "editor_qt/logic/typed_numbers.h"
#include "editor_qt/logic/view_shapes.h"

#include <optional>
#include <string>
#include <utility>
#include <vector>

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
		/// The other axes: the object's own when it goes by the world's, else the world's
		bool local = false;

		/// X, Y and Z, with Shift for a plane. The same again goes to the other axes, then off. False for another key
		bool Take(const Key& key);
		bool Free(int which) const { return kind == Kind::None || (kind == Kind::Axis) == (which == axis); }
	};

	/// Moves, turns, scales or mirrors what's selected, objects or parts of a mesh. G, R and S go from one to another
	class TransformOperation : public Operation
	{
	public:
		enum class Way
		{
			Move,
			Rotate,
			/// By two angles, around the view's axes
			Trackball,
			Scale,
			Mirror,
		};

		explicit TransformOperation(Way way);

		/// Copies what's selected, and it's the copies that move
		void Duplicate() { copies_ = true; }
		/// Goes by these, and what's changed on the way is changed in them
		void Use(Proportional& proportional) { keep_ = &proportional; }
		/// Started from a gizmo's handle
		void Hold(const AxisLock& lock);

		std::string Name() const override;
		void Do(Stage& stage, bool last) override;
		bool Begin(const Editor& editor, const Pointer& at, bool drag) override;
		Step On(const Editor& editor, const OperationInput& input) override;
		std::string Status(const Editor& editor) const override;
		std::vector<Hint> Hints() const override;
		void Draw(const Editor& editor, const ViewState& view, const MarkColors& colors, ViewShapes& shapes) const override;
		std::vector<PropertyRow> Settings(const Editor& editor, Changed changed) override;

		AxisLock& Lock() { return lock_; }

	protected:
		/// Its axes and place instead of what the menus say
		void Fix(const AxisSet& axes, const math::Vector3d& pivot);
		void SetOrientation(std::string orientation);
		/// The axes the numbers are along
		AxisSet AxesNow() const;

		/// Along the axes. Units for a move, factors for a scale
		math::Vector3d values_;
		/// Whether G, R and S and the like are for it
		bool only_ = false;

	private:
		void Restart(Way way, const Pointer& at);
		void Follow(const Editor& editor, const Pointer& at);
		void FollowMove(double grid);
		void FollowTurn(double step);
		void FollowScale(double grid, bool fine);
		void PickAxis(const Pointer& at);
		void CountNumbers();
		void TakeNumbers();
		bool TakeKey(const Key& key);

		/// Global, Local, Normal or View
		std::string OrientationNow() const;
		std::string LockText() const;
		/// Whether each object goes along its own axes
		bool Own() const;
		Motion MotionIn(const TransformFrame& frame) const;
		bool Still() const { return MotionIn({}).Still(); }
		/// Where the pivot is over the view, its middle when it's behind the eye
		FlatLine::Point PivotIn(const ViewState& view) const;
		/// How far what's selected goes from the pivot along each axis, the farther side
		math::Vector3d Sides();
		/// Whether what's around goes along
		bool Spreads() const;

		/// Moves or scales less when it would take something past where a map ends. reach is around all of it
		void KeepInside(const Box& reach);
		void DoObjects(Stage& stage, bool last);
		void DoParts(Stage& stage, bool last);
		void MakeBase(const hammermesh::MeshData& mesh, MeshPartsPtr parts);
		void FindNear(const math::Matrix3x4d& world);

		Way way_;
		bool copies_ = false;
		std::string orientation_;
		AxisLock lock_;
		/// Clockwise as it's seen, or around the locked axis
		double angle_ = 0.0;
		double roll_[2] = {};
		TypedNumbers typed_{3};

		/// The active object's
		AxisSet local_ = WorldAxes;
		std::optional<AxisSet> normal_;
		AxisSet view_ = WorldAxes;
		std::optional<AxisSet> fixed_;
		math::Vector3d pivot_;
		bool individual_ = false;

		Proportional near_;
		Proportional* keep_ = nullptr;

		std::vector<ObjectPtr> objects_;
		struct Copied
		{
			Object object;
			bool moves = false;
		};
		std::vector<Copied> copied_;
		Selection copiedSelection_;

		// the mesh in Edit Mode
		bool edit_ = false;
		Placement placement_;
		MeshPtr before_;
		MeshPartsPtr picked_;
		/// With the copies
		MeshPtr base_;
		MeshPartsPtr parts_;
		/// base_ with whole_ looking the other way
		MeshPtr turned_;
		std::vector<std::uint32_t> vertices_;
		/// Around them in the world, made when it's needed
		std::optional<Box> around_;
		/// Faces all of whose vertices are selected, by island
		std::vector<std::vector<std::uint32_t>> whole_;
		Islands islands_;
		std::vector<Reach> reach_;
		std::optional<bool> reached_;
		struct Near
		{
			std::vector<std::uint32_t> vertices;
			std::vector<float> parts;
			std::vector<std::uint32_t> islands;
			std::optional<Proportional> of;
		};
		Near found_;
		std::optional<std::pair<AxisSet, math::Vector3d>> sides_;

		// the mouse
		bool byHand_ = false;
		bool drag_ = false;
		bool held_ = false;
		bool moved_ = false;
		bool picking_ = false;
		/// Shift Tab
		bool turnSnap_ = false;
		Pointer from_;
		Ray start_;
		/// What it takes its depth from
		math::Vector3d grip_;
		/// What lands on the grid
		math::Vector3d snapped_;
		/// Slower with Shift, so not always where the mouse is
		double x_ = 0.0;
		double y_ = 0.0;
		/// How far round the pivot the mouse went, in degrees
		double swept_ = 0.0;
		Pointer last_;
	};

	/// The mesh with its selected vertices moved. placement is its object's, lock whether textures go along
	MeshPtr MoveParts(const hammermesh::MeshData& mesh, const MeshParts& parts, const Placement& placement, const Motion& motion, bool lock);

	/// Only moves
	class MoveOperation : public TransformOperation
	{
	public:
		MoveOperation() : TransformOperation(Way::Move) { only_ = true; }
		MoveOperation(const math::Vector3d& by, bool local);

		/// Along its axes
		const math::Vector3d& By() const { return values_; }
		math::Vector3d World() const;
		/// By() is along these from then on, until a key for an axis goes to the world's
		void SetAxes(const AxisSet& axes, const math::Vector3d& pivot) { Fix(axes, pivot); }
	};
}
