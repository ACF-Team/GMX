#include "editor_qt/logic/transform.h"

#include "editor/bounds.h"
#include "editor_qt/logic/numbers.h"
#include "editor_qt/logic/view_picture.h"
#include "gmx/math/transform.h"

#include <algorithm>
#include <cmath>

namespace gmx::editor
{
	using math::Vector3d;

	namespace
	{
		constexpr const char* AxisNames[] = {"X", "Y", "Z"};
		constexpr double Farthest = 16777216.0;

		std::array<Vector3d, 3> AxesOf(const Object& object)
		{
			const auto matrix = MatrixOf({{}, object.placement.angles, {1.0, 1.0, 1.0}});
			return {matrix.Column(0), matrix.Column(1), matrix.Column(2)};
		}
	}

	bool AxisLock::Take(const Key& key)
	{
		if (key.ctrl || key.alt || key.name.size() != 1 || key.name[0] < 'X' || key.name[0] > 'Z')
			return false;
		const int which = key.name[0] - 'X';
		const auto to = key.shift ? Kind::Plane : Kind::Axis;
		if (kind != to || axis != which)
			*this = {to, which, false};
		else if (!local)
			local = true;
		else
			*this = {};
		return true;
	}

	Vector3d MoveOperation::World() const
	{
		return Axes()[0] * by_.x + Axes()[1] * by_.y + Axes()[2] * by_.z;
	}

	void MoveOperation::SetAxes(const std::array<Vector3d, 3>& axes, const Vector3d& pivot)
	{
		axes_ = axes;
		given_ = true;
		pivot_ = pivot;
	}

	void MoveOperation::Do(Stage& stage, bool last)
	{
		const auto by = World();
		if (by == Vector3d{})
			return;
		if (stage.partsBefore)
		{
			const auto mesh = stage.Mesh();
			if (!mesh)
				return;
			const auto own = VectorRotate(by, InverseOf(stage.draft.Find(stage.editing)->placement));
			auto moved = std::make_shared<hammermesh::MeshData>(*mesh);
			for (const auto vertex : stage.partsBefore->Vertices())
			{
				auto& at = moved->positions.Write(vertex);
				at = {at.x + own.x, at.y + own.y, at.z + own.z};
			}
			stage.SetMesh(std::move(moved), stage.partsBefore);
			return;
		}
		if (!last)
		{
			auto matrix = math::Matrix3x4d::Identity();
			matrix.SetOrigin(by);
			// each along its own axes otherwise
			if (!lock_.local || stage.before.Size() == 1)
				return stage.Carry(matrix);
		}
		for (const auto& found : stage.editor.SelectedToChange())
		{
			auto object = *found;
			if (lock_.local && stage.before.Size() > 1)
			{
				const auto axes = AxesOf(object);
				object.placement.origin += axes[0] * by_.x + axes[1] * by_.y + axes[2] * by_.z;
			}
			else
				object.placement.origin += by;
			stage.draft.Put(std::move(object));
		}
	}

	bool MoveOperation::Begin(const Editor& editor, const Pointer& at, bool drag)
	{
		if (const auto* active = editor.Active())
			own_ = AxesOf(*active);
		if (!at.view)
			return false;
		drag_ = drag;
		from_ = last_ = at;
		x_ = at.x;
		y_ = at.y;
		const auto box = editor.SelectedBounds();
		if (box.Empty())
			return false;
		if (!given_)
			pivot_ = box.Centre();
		snapped_ = box.low;
		CountTyped();
		return true;
	}

	void MoveOperation::Follow(const Editor& editor, const Pointer& at)
	{
		const double slow = at.shift ? 0.1 : 1.0;
		x_ += (at.x - last_.x) * slow;
		y_ += (at.y - last_.y) * slow;
		last_ = at;
		const auto& camera = from_.view->camera;
		const int height = from_.view->height;
		const auto from = camera.RayAt(from_.x, from_.y, height), to = camera.RayAt(x_, y_, height);
		const auto forward = camera.Forward();
		// as far as the pivot is
		const auto at_ = [&](const Ray& ray, const Vector3d& normal) {
			const double facing = Dot(ray.along, normal);
			return ray.At(Dot(pivot_ - ray.from, normal) / (std::abs(facing) > 1.0e-6 ? facing : 1.0e-6));
		};
		const auto free = at_(to, forward) - at_(from, forward);
		const auto& axes = Axes();
		Vector3d by;
		if (lock_.kind == AxisLock::Kind::Axis)
		{
			// where the axis passes nearest to the mouse, seen straight on
			const auto& axis = axes[static_cast<std::size_t>(lock_.axis)];
			auto normal = forward - axis * Dot(forward, axis);
			const double size = Length(normal);
			if (size > 0.05)
				by[static_cast<std::size_t>(lock_.axis)] = Dot(at_(to, normal / size) - at_(from, normal / size), axis);
			else
				by[static_cast<std::size_t>(lock_.axis)] = -(y_ - from_.y) * camera.UnitsPerPixel(height);
		}
		else if (lock_.kind == AxisLock::Kind::Plane)
		{
			const auto& normal = axes[static_cast<std::size_t>(lock_.axis)];
			const auto across = std::abs(Dot(normal, forward)) > 0.1 ? at_(to, normal) - at_(from, normal) : free;
			for (int axis = 0; axis < 3; ++axis)
				by[static_cast<std::size_t>(axis)] = lock_.Free(axis) ? Dot(across, axes[static_cast<std::size_t>(axis)]) : 0.0;
		}
		else
			by = Along() ? Vector3d{Dot(free, axes[0]), Dot(free, axes[1]), Dot(free, axes[2])} : free;
		if (editor.snap != at.ctrl)
		{
			const double grid = editor.grid;
			for (std::size_t axis = 0; axis < 3; ++axis)
			{
				if (!lock_.Free(static_cast<int>(axis)))
					continue;
				// onto the grid, or along its own axes by whole steps of it
				const double start = Along() ? 0.0 : snapped_[axis];
				// a view from a side doesn't move it off the plane it's in
				if (std::abs(by[axis]) > 1.0e-6)
					by[axis] = std::round((start + by[axis]) / grid) * grid - start;
			}
		}
		by_ = by;
	}

	Operation::Step MoveOperation::On(const Editor& editor, const OperationInput& input)
	{
		using Kind = OperationInput::Kind;
		using Button = OperationInput::Button;
		switch (input.kind)
		{
		case Kind::Press:
			return input.button == Button::Right ? Step::Cancelled : input.button == Button::Left && !drag_ ? Step::Done : Step::Pass;
		case Kind::Release:
			return drag_ && input.button == Button::Left ? Step::Done : Step::Same;
		case Kind::Wheel:
			return Step::Pass;
		case Kind::KeyUp:
			return Step::Same;
		case Kind::Key:
			if (input.key.name == "Esc")
				return Step::Cancelled;
			if (input.key.name == "Enter" || input.key.name == "Space" || input.key.name == "Numpad Enter")
				return Step::Done;
			if (auto to = given_ ? AxisLock() : lock_; to.Take(input.key))
			{
				lock_ = to;
				given_ = false;
				axes_ = World3;
				CountTyped();
			}
			else if (!typed_.Take(input.key))
				return Step::Same;
			break;
		case Kind::Move:
			break;
		}
		Follow(editor, input.at);
		if (typed_.Any())
		{
			std::size_t field = 0;
			for (int axis = 0; axis < 3; ++axis)
				by_[static_cast<std::size_t>(axis)] = lock_.Free(axis) ? typed_[field++].value_or(0.0) : 0.0;
		}
		return Step::Goes;
	}

	std::string MoveOperation::Status(const Editor&) const
	{
		std::string text;
		std::size_t field = 0;
		for (int axis = 0; axis < 3; ++axis)
		{
			if (!lock_.Free(axis))
				continue;
			const auto typed = typed_.Text(field++);
			text += std::string(text.empty() ? "" : "   ") + "D" + AxisNames[axis] + ": " + (typed.empty() ? NumberText(by_[static_cast<std::size_t>(axis)], 3) : typed);
		}
		text += "   (" + NumberText(Length(by_), 3) + ")";
		if (lock_.kind != AxisLock::Kind::None)
			text += std::string(lock_.kind == AxisLock::Kind::Plane ? "   locking " : "   along ") + (given_ ? "normal " : lock_.local ? "local " : "global ") + AxisNames[lock_.axis];
		return text;
	}

	void MoveOperation::Draw(const Editor&, const ViewState&, const MarkColors& colors, ViewShapes& shapes) const
	{
		if (lock_.kind == AxisLock::Kind::None || !from_.view)
			return;
		for (int axis = 0; axis < 3; ++axis)
		{
			if (!lock_.Free(axis))
				continue;
			const auto& along = Axes()[static_cast<std::size_t>(axis)];
			shapes.over.push_back({pivot_ - along * Farthest, pivot_ + along * Farthest, colors.axes[axis], 1.0f});
		}
	}

	std::vector<PropertyRow> MoveOperation::Settings(const Editor& editor, Changed changed)
	{
		std::vector<PropertyRow> rows;
		for (int axis = 0; axis < 3; ++axis)
		{
			Property number;
			number.kind = Property::Kind::Number;
			number.value = by_[static_cast<std::size_t>(axis)];
			number.step = editor.snap ? editor.grid : 1.0;
			number.wholeSteps = editor.snap;
			number.atRight = true;
			number.min = -2.0 * Farthest;
			number.max = 2.0 * Farthest;
			number.set = [this, axis, changed](const Value& to, bool again) {
				by_[static_cast<std::size_t>(axis)] = std::get<double>(to);
				changed(again);
			};
			auto& row = rows.emplace_back();
			row.label = axis == 0 ? "Move X" : AxisNames[axis];
			row.fields.push_back(std::move(number));
		}
		Property orientation;
		orientation.kind = Property::Kind::Choice;
		orientation.choices = {{"global", "Global"}, {"local", "Local"}};
		orientation.value = std::string(lock_.local ? "local" : "global");
		orientation.set = [this, changed](const Value& to, bool) {
			lock_.local = std::get<std::string>(to) == "local";
			changed(false);
		};
		auto& row = rows.emplace_back();
		row.label = "Orientation";
		row.fields.push_back(std::move(orientation));
		return rows;
	}
}
