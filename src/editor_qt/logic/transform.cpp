#include "editor_qt/logic/transform.h"

#include "editor/bounds.h"
#include "editor/pick.h"
#include "editor_qt/logic/each_in.h"
#include "editor_qt/logic/mesh_tool.h"
#include "editor_qt/logic/numbers.h"
#include "editor_qt/logic/texture_lock.h"
#include "editor_qt/logic/view_picture.h"
#include "gmx/math/transform.h"

#include <algorithm>
#include <cmath>
#include <tuple>
#include <utility>

namespace gmx::editor
{
	using math::Matrix3x4d;
	using math::Vector3d;

	namespace
	{
		constexpr const char* AxisNames[] = {"X", "Y", "Z"};
		constexpr double Farthest = FarthestPlace;
		/// How many objects are changed one by one while it's only shown
		constexpr std::size_t Few = 1024;
		/// A whole mesh with more is only carried
		constexpr std::size_t ManyVertices = 20000;
		constexpr Vector3d One{1.0, 1.0, 1.0};

		/// fn( i, where it is ) says where each vertex goes
		template <class Fn>
		void MoveVertices(hammermesh::MeshData& mesh, const std::vector<std::uint32_t>& vertices, Fn&& fn)
		{
			EachIn(mesh.positions, vertices, [&](std::size_t i, hammermesh::Double3& at) {
				const Vector3d to = fn(i, Vector3d{at.x, at.y, at.z});
				at = {to.x, to.y, to.z};
			});
		}

		/// A model's one size, in its settings when it's there
		void ScaleModel(Object& object, double by)
		{
			const auto key = [](const auto& setting) { return setting.first == "modelscale"; };
			auto entity = *object.entity;
			const auto found = std::ranges::find_if(entity.settings, key);
			const auto was = found != entity.settings.end() ? ParseNumber(found->second.Str()) : std::nullopt;
			if (!was)
			{
				object.placement.scale *= by;
				return;
			}
			found->second = NumberText(*was * by);
			object.entity = std::make_shared<const Entity>(std::move(entity));
		}

		/// Whether all of a face's vertices are selected
		bool IsWhole(const hammermesh::MeshData& mesh, const MeshParts& parts, std::uint32_t face)
		{
			const auto first = mesh.FaceStart(face), end = first + mesh.FaceSize(face);
			auto corner = first;
			while (corner < end && parts.vertices[mesh.cornerVerts[corner]])
				++corner;
			return corner == end && end > first;
		}

		/// Where the mouse holds what's selected, when that's what is under it
		std::optional<Vector3d> SelectedUnder(const Editor& editor, const Pointer& at)
		{
			const auto ray = at.view->camera.RayAt(at.x, at.y, at.view->height);
			PickChoice choice;
			choice.locked = true;
			choice.backs = false;
			choice.slope = 0.0;
			if (editor.mode == Mode::Edit)
			{
				const auto& object = editor.Shown(editor.Editing());
				const auto hit = object ? PickOn(object, ray, choice) : std::nullopt;
				const auto parts = editor.Parts();
				const auto mesh = editor.EditedMesh();
				if (!hit || !parts || !mesh || hit->part >= mesh->FaceCount())
					return std::nullopt;
				const auto first = mesh->FaceStart(hit->part);
				for (auto corner = first; corner < first + mesh->FaceSize(hit->part); ++corner)
				{
					if (parts->vertices[mesh->cornerVerts[corner]])
						return hit->point;
				}
				return std::nullopt;
			}
			for (const auto& hit : PickAll(editor.Map(), editor.Places(), ray, choice))
			{
				if (hit.along > 0.0 && editor.IsSelected(*hit.object))
					return hit.point;
			}
			return std::nullopt;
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

	TransformOperation::TransformOperation(Way way) : way_(way)
	{
		if (way == Way::Scale)
			values_ = One;
		CountNumbers();
	}

	void TransformOperation::Hold(const AxisLock& lock)
	{
		lock_ = lock;
		held_ = true;
		CountNumbers();
	}

	void TransformOperation::Fix(const AxisSet& axes, const Vector3d& pivot)
	{
		fixed_ = axes;
		pivot_ = pivot;
	}

	void TransformOperation::SetOrientation(std::string orientation)
	{
		orientation_ = std::move(orientation);
	}

	std::string TransformOperation::Name() const
	{
		if (copies_)
			return edit_ ? "Duplicate" : "Duplicate Objects";
		constexpr const char* names[] = {"Move", "Rotate", "Trackball", "Scale", "Mirror"};
		return names[static_cast<int>(way_)];
	}

	std::string TransformOperation::OrientationNow() const
	{
		if (lock_.kind != AxisLock::Kind::None && lock_.local)
			return !fixed_ && orientation_ == orientations::Global ? orientations::Local : orientations::Global;
		return orientation_;
	}

	AxisSet TransformOperation::AxesNow() const
	{
		const auto name = OrientationNow();
		if (fixed_ && !(lock_.kind != AxisLock::Kind::None && lock_.local))
			return *fixed_;
		return name == orientations::Local ? local_ : name == orientations::Normal ? normal_.value_or(local_) : name == orientations::View ? view_ : WorldAxes;
	}

	bool TransformOperation::Own() const
	{
		if (objects_.size() < 2 || fixed_ || (lock_.kind == AxisLock::Kind::None && (byHand_ || way_ == Way::Rotate)))
			return false;
		const auto name = OrientationNow();
		return name == orientations::Local || name == orientations::Normal;
	}

	Motion TransformOperation::MotionIn(const TransformFrame& frame) const
	{
		const auto& axes = frame.axes;
		switch (way_)
		{
		case Way::Move:
			return Motion::Move(axes == WorldAxes ? values_ : axes[0] * values_.x + axes[1] * values_.y + axes[2] * values_.z);
		case Way::Rotate:
			return Motion::Turn(frame.pivot, lock_.kind == AxisLock::Kind::None ? -view_[2] : axes[static_cast<std::size_t>(lock_.axis)], angle_);
		case Way::Trackball:
		{
			auto axis = view_[0] * roll_[0] + view_[1] * roll_[1];
			const double degrees = Normalize(axis);
			return Motion::Turn(frame.pivot, axis, degrees);
		}
		case Way::Scale:
			return Motion::Scale(frame.pivot, axes, values_);
		case Way::Mirror:
		{
			auto factors = One;
			for (int axis = 0; axis < 3; ++axis)
			{
				if (lock_.kind != AxisLock::Kind::None && lock_.Free(axis))
					factors[static_cast<std::size_t>(axis)] = -1.0;
			}
			return Motion::Scale(frame.pivot, axes, factors);
		}
		}
		return Motion::Move({});
	}

	void TransformOperation::Do(Stage& stage, bool last)
	{
		if (edit_)
			DoParts(stage, last);
		else
			DoObjects(stage, last);
	}

	void TransformOperation::KeepInside(const Box& reach)
	{
		if ((way_ != Way::Move && way_ != Way::Scale) || reach.Empty())
			return;
		const auto wanted = values_, still = way_ == Way::Scale ? One : Vector3d{};
		const auto fits = [&](double part) {
			values_ = still + (wanted - still) * part;
			const auto motion = MotionIn({pivot_, AxesNow()}).At();
			for (int i = 0; i < 8; ++i)
			{
				const auto at = motion.Of(reach.Corner(i));
				// not a number isn't either
				if (!(std::abs(at.x) <= Farthest && std::abs(at.y) <= Farthest && std::abs(at.z) <= Farthest))
					return false;
			}
			return true;
		};
		if (fits(1.0))
			return;
		// one that's past it already can come back
		if (!fits(0.0))
		{
			values_ = wanted;
			return;
		}
		double low = 0.0, high = 1.0;
		for (int i = 0; i < 60; ++i)
		{
			const double middle = (low + high) * 0.5;
			(fits(middle) ? low : high) = middle;
		}
		fits(low);
	}

	void TransformOperation::DoObjects(Stage& stage, bool last)
	{
		Box places;
		for (const auto& object : objects_)
			places.Add(object->placement.origin);
		KeepInside(places);
		const bool still = Still();
		if (copies_ && last)
			stage.SetSelection(copiedSelection_);
		if (still && !copies_)
			return;
		const bool own = Own(), lock = stage.editor.textureLock;
		const bool one = objects_.size() < 2 || (!own && (!individual_ || way_ == Way::Move));
		const auto motionOf = [&](const Object& object) {
			return MotionIn({individual_ && !fixed_ ? object.placement.origin : pivot_, own ? AxesOf(object.placement) : AxesNow()});
		};
		const auto all = objects_.empty() ? Motion() : motionOf(*objects_.front());
		const auto moved = [&](const Object& from) {
			auto object = from;
			const auto motion = one ? all : motionOf(from);
			const bool point = std::holds_alternative<std::monostate>(from.shape);
			object.placement = motion.Of(from.placement, !point);
			// each may go its own way
			for (std::size_t axis = 0; axis < 3; ++axis)
			{
				object.placement.origin[axis] = std::clamp(object.placement.origin[axis], -Farthest, Farthest);
				object.placement.scale[axis] = std::clamp(object.placement.scale[axis], -2.0 * Farthest, 2.0 * Farthest);
			}
			const auto* info = point && from.entity && way_ == Way::Scale ? stage.editor.entities.Find(from.entity->classname.Str()) : nullptr;
			if (info && std::ranges::any_of(info->keys, [](const EntityInfo::Key& key) { return key.name == "modelscale"; }))
			{
				if (const double size = std::cbrt(std::abs(motion.At().Volume())); size > 0.0)
					ScaleModel(object, size);
			}
			if (!lock)
				LeaveTexture(object, from.placement);
			return object;
		};
		if (last)
		{
			for (const auto& each : copied_)
				stage.draft.Put(each.moves ? moved(each.object) : each.object);
			for (std::size_t i = 0; i < objects_.size() && !copies_; ++i)
				stage.draft.Put(moved(*objects_[i]));
			return;
		}
		// what's selected goes with the mouse, the copies stay in its place
		for (const auto& each : copied_)
			stage.draft.Put(each.object);
		if (still)
			return;
		const auto affine = all.At();
		const auto same = [&] {
			return !affine.Mirrors() && std::ranges::all_of(objects_, [&](const ObjectPtr& object) { return all.Keeps(object->placement) && (lock || !HasBrushFaces(*object)); });
		};
		if (one && (objects_.size() > Few || same()))
			return stage.Carry(affine.Matrix());
		for (const auto& object : objects_)
			stage.draft.Put(moved(*object));
	}

	void TransformOperation::MakeBase(const hammermesh::MeshData& mesh, MeshPartsPtr parts)
	{
		turned_.reset();
		reached_.reset();
		found_ = {};
		parts_ = std::move(parts);
		base_ = before_;
		if (copies_)
		{
			auto opened = OpenMesh(mesh, *parts_);
			const auto kind = parts_->kind;
			const auto copies = opened.Duplicate({parts_->Vertices(), parts_->Edges(), parts_->Faces()});
			opened.SelectNone();
			for (const auto v : copies.to.vertices)
				opened.SelectVertex(v, true);
			for (const auto e : copies.to.edges)
				opened.SelectEdge(e, true);
			for (const auto f : copies.to.faces)
				opened.SelectFace(f, true);
			std::tie(base_, parts_) = CloseMesh(opened, kind);
		}
		vertices_ = parts_->Vertices();
		islands_ = {};
		if (individual_ && !fixed_)
			islands_ = IslandsOf(*base_, *parts_, vertices_, MatrixOf(placement_));
		whole_.assign(std::max<std::size_t>(islands_.middles.size(), 1), {});
		std::vector<std::uint32_t> islandOf(islands_.of.empty() ? 0 : base_->VertexCount());
		for (std::size_t i = 0; i < islands_.of.size(); ++i)
			islandOf[vertices_[i]] = islands_.of[i];
		for (std::uint32_t face = 0; face < base_->FaceCount(); ++face)
		{
			if (IsWhole(*base_, *parts_, face))
				whole_[islandOf.empty() ? 0 : islandOf[base_->cornerVerts[base_->FaceStart(face)]]].push_back(face);
		}
	}

	void TransformOperation::FindNear(const Matrix3x4d& world)
	{
		if (reached_ != near_.connected)
		{
			reach_ = ReachFrom(*base_, *parts_, world, near_.connected);
			reached_ = near_.connected;
			found_.of.reset();
		}
		if (found_.of == near_)
			return;
		const auto end = std::ranges::lower_bound(reach_, near_.size, {}, [](const Reach& reach) { return static_cast<double>(reach.distance); });
		std::vector<Reach> some(reach_.begin(), end);
		std::ranges::sort(some, {}, &Reach::vertex);
		found_ = {};
		for (const auto& reach : some)
		{
			const double part = near_.Part(reach.distance, reach.vertex);
			if (part <= 0.0)
				continue;
			found_.vertices.push_back(reach.vertex);
			found_.parts.push_back(static_cast<float>(part));
			if (!islands_.of.empty())
				found_.islands.push_back(islands_.of[static_cast<std::size_t>(std::ranges::lower_bound(vertices_, reach.nearest) - vertices_.begin())]);
		}
		found_.of = near_;
	}

	bool TransformOperation::Spreads() const
	{
		return edit_ && near_.on && !copies_ && way_ != Way::Mirror;
	}

	void TransformOperation::DoParts(Stage& stage, bool last)
	{
		const auto mesh = stage.Mesh();
		if (!mesh || !stage.partsBefore || !stage.partsBefore->Fits(*mesh))
			return;
		if (!base_ || mesh != before_)
		{
			before_ = mesh;
			placement_ = stage.draft.Find(stage.editing)->placement;
			around_.reset();
			MakeBase(*mesh, stage.partsBefore);
		}
		if (vertices_.empty() || (Still() && !copies_))
			return;
		const auto world = MatrixOf(placement_), inverse = InverseOf(placement_);
		if (!around_)
		{
			around_.emplace();
			for (const auto vertex : vertices_)
			{
				const auto& at = base_->positions[vertex];
				around_->Add(VectorTransform(Vector3d{at.x, at.y, at.z}, world));
			}
		}
		KeepInside(*around_);
		const auto axes = AxesNow();
		std::vector<Motion> motions;
		std::vector<Affine> affines;
		if (islands_.of.empty())
			motions.push_back(MotionIn({pivot_, axes}));
		for (const auto& middle : islands_.middles)
			motions.push_back(MotionIn({middle, axes}));
		for (const auto& motion : motions)
			affines.push_back(Into(motion.At(), world, inverse));

		const bool turns = affines.front().Mirrors();
		// a big mesh goes as it is while it's dragged
		if (!last && !copies_ && !turns && islands_.of.empty() && vertices_.size() > ManyVertices && vertices_.size() == base_->VertexCount() && motions.front().Keeps(placement_))
			return stage.Carry(motions.front().At().Matrix());
		if (turns && !turned_)
		{
			auto turned = std::make_shared<hammermesh::MeshData>(*base_);
			for (const auto& faces : whole_)
				TurnRound(*turned, faces);
			turned_ = std::move(turned);
		}
		auto moved = std::make_shared<hammermesh::MeshData>(turns ? *turned_ : *base_);
		if (islands_.of.empty())
			MoveVertices(*moved, vertices_, [&](std::size_t, const Vector3d& at) { return affines.front().Of(at); });
		else
			MoveVertices(*moved, vertices_, [&](std::size_t i, const Vector3d& at) { return affines[islands_.of[i]].Of(at); });
		if (Spreads())
		{
			FindNear(world);
			MoveVertices(*moved, found_.vertices, [&](std::size_t i, const Vector3d& at) {
				const auto& motion = motions[found_.islands.empty() ? 0 : found_.islands[i]];
				return Into(motion.At(found_.parts[i]), world, inverse).Of(at);
			});
		}
		for (std::size_t i = 0; i < whole_.size(); ++i)
			MoveTexture(*moved, *base_, whole_[i], affines[i].Matrix(), world, stage.editor.textureLock);
		stage.SetMesh(std::move(moved), parts_);
	}

	bool TransformOperation::Begin(const Editor& editor, const Pointer& at, bool drag)
	{
		edit_ = editor.mode == Mode::Edit;
		if (orientation_.empty())
			orientation_ = editor.orientation;
		if (keep_)
			near_ = *keep_;
		if (at.view)
			view_ = AxesOf(at.view->camera);
		else if (editor.view)
			view_ = AxesOf(editor.view->camera);
		local_ = AxesFor(editor, orientations::Local, nullptr);
		if (edit_)
		{
			before_ = editor.EditedMesh();
			picked_ = editor.Parts();
			if (const auto& object = editor.Shown(editor.Editing()))
				placement_ = object->placement;
		}
		else
			objects_ = editor.SelectedToChange();
		if (!fixed_)
		{
			const auto pivot = PivotFor(editor, editor.pivot);
			if (!pivot)
				return false;
			pivot_ = *pivot;
			individual_ = editor.pivot == pivots::Individual;
			if (orientation_ == orientations::Normal)
				normal_ = AxesFor(editor, orientations::Normal, nullptr);
		}
		if (copies_ && !edit_)
		{
			auto copies = CopiesOf(editor.SelectedWithInside(), editor.selection.Active(), editor.Map().Objects());
			for (auto& object : copies.objects)
			{
				const bool moves = !IsFolder(object) && !object.locked;
				copied_.push_back({std::move(object), moves});
			}
			copiedSelection_.Set(std::move(copies.outer));
			if (copies.active)
				copiedSelection_.Add(copies.active);
		}
		if (!at.view)
			return false;
		byHand_ = true;
		drag_ = drag;
		const auto box = SelectionBox(editor, objects_);
		snapped_ = box.Empty() ? pivot_ : box.low;
		// point entities by their own places, not their boxes
		if (!objects_.empty() && std::ranges::all_of(objects_, [](const ObjectPtr& object) { return std::holds_alternative<std::monostate>(object->shape); }))
		{
			Box points;
			for (const auto& object : objects_)
				points.Add(object->placement.origin);
			snapped_ = points.low;
		}
		grip_ = pivot_;
		if (const auto under = SelectedUnder(editor, at))
			grip_ = *under;
		else if (const auto& camera = at.view->camera; !camera.orthographic && Dot(grip_ - camera.Position(), camera.Forward()) < 1.0)
			grip_ = camera.target;
		Restart(way_, at);
		return true;
	}

	void TransformOperation::Restart(Way way, const Pointer& at)
	{
		way_ = way;
		values_ = way == Way::Scale ? One : Vector3d{};
		angle_ = swept_ = 0.0;
		roll_[0] = roll_[1] = 0.0;
		from_ = last_ = at;
		x_ = at.x;
		y_ = at.y;
		start_ = at.view->camera.RayAt(at.x, at.y, at.view->height);
		typed_.Clear();
		CountNumbers();
	}

	void TransformOperation::CountNumbers()
	{
		const bool free = lock_.kind == AxisLock::Kind::None;
		switch (way_)
		{
		case Way::Move:
			typed_.SetCount(free ? 3 : lock_.kind == AxisLock::Kind::Axis ? 1 : 2);
			break;
		case Way::Scale:
			typed_.SetCount(lock_.kind == AxisLock::Kind::Plane ? 2 : 1);
			break;
		case Way::Trackball:
			typed_.SetCount(2);
			break;
		case Way::Rotate:
		case Way::Mirror:
			typed_.SetCount(1);
			break;
		}
	}

	FlatLine::Point TransformOperation::PivotIn(const ViewState& view) const
	{
		const auto seen = view.camera.See(pivot_, view.height);
		return view.camera.orthographic || seen.depth > 1.0 ? FlatLine::Point{seen.x, seen.y} : FlatLine::Point{};
	}

	void TransformOperation::Follow(const Editor& editor, const Pointer& at)
	{
		const double slow = at.shift ? 0.1 : 1.0;
		const double wasX = last_.x, wasY = last_.y;
		x_ += (at.x - wasX) * slow;
		y_ += (at.y - wasY) * slow;
		last_ = at;
		const auto middle = PivotIn(*from_.view);
		const double ax = wasX - middle.x, ay = wasY - middle.y, bx = at.x - middle.x, by = at.y - middle.y;
		if (std::hypot(ax, ay) > 0.5 && std::hypot(bx, by) > 0.5)
			swept_ += math::RadToDeg(std::atan2(ax * by - ay * bx, ax * bx + ay * by)) * slow;
		if (picking_)
			PickAxis(at);

		const bool snaps = (editor.snap != turnSnap_) != at.ctrl;
		switch (way_)
		{
		case Way::Move:
			FollowMove(snaps ? editor.grid : 0.0);
			break;
		case Way::Rotate:
		case Way::Trackball:
			FollowTurn(!snaps ? 0.0 : at.shift ? 5.0 : 15.0);
			break;
		case Way::Scale:
			FollowScale(snaps ? editor.grid : 0.0, at.shift);
			break;
		case Way::Mirror:
			break;
		}
		TakeNumbers();
	}

	void TransformOperation::FollowMove(double grid)
	{
		const auto& camera = from_.view->camera;
		const int height = from_.view->height;
		const auto to = camera.RayAt(x_, y_, height);
		const auto forward = camera.Forward();
		const auto toward = camera.orthographic ? forward : math::Normalized(grip_ - camera.Position());
		const double most = camera.orthographic ? Box::Infinity : 64.0 * std::max(Distance(grip_, camera.Position()), 1.0);
		// past the horizon it's as far as it gets
		const auto on = [&](const Ray& ray, const Vector3d& normal) {
			const double facing = Dot(ray.along, normal), t = Dot(grip_ - ray.from, normal) / (std::abs(facing) > 1.0e-9 ? facing : 1.0e-9);
			return ray.At(camera.orthographic || (t > 0.0 && t < most) ? t : most);
		};
		const auto free = on(to, forward) - on(start_, forward);
		const auto axes = AxesNow();
		const auto along = static_cast<std::size_t>(lock_.axis);
		Vector3d by;
		if (lock_.kind == AxisLock::Kind::Axis)
		{
			// where the axis passes nearest to the mouse, seen straight on
			const auto& axis = axes[along];
			const auto normal = toward - axis * Dot(toward, axis);
			const double size = Length(normal);
			if (size > 0.05)
				by[along] = Dot(on(to, normal / size) - on(start_, normal / size), axis);
			else
				by[along] = -(y_ - from_.y) * camera.UnitsPerPixel(height);
		}
		else
		{
			const bool across = lock_.kind == AxisLock::Kind::Plane && std::abs(Dot(axes[along], toward)) > 0.05;
			const auto all = across ? on(to, axes[along]) - on(start_, axes[along]) : free;
			for (int axis = 0; axis < 3; ++axis)
				by[static_cast<std::size_t>(axis)] = lock_.Free(axis) ? Dot(all, axes[static_cast<std::size_t>(axis)]) : 0.0;
		}
		for (std::size_t axis = 0; grid > 0.0 && axis < 3; ++axis)
		{
			// onto the grid, or by whole steps of it along other axes
			const double start = axes == WorldAxes ? snapped_[axis] : 0.0;
			// a view from a side doesn't move it off the plane it's in
			if (lock_.Free(static_cast<int>(axis)) && std::abs(by[axis]) > 1.0e-6)
				by[axis] = std::round((start + by[axis]) / grid) * grid - start;
		}
		values_ = by;
	}

	void TransformOperation::FollowTurn(double step)
	{
		constexpr double degreesPerPixel = 0.57;
		const auto snapped = [&](double degrees) { return step > 0.0 ? std::round(degrees / step) * step + 0.0 : degrees; };
		if (way_ == Way::Trackball)
		{
			roll_[0] = snapped((y_ - from_.y) * degreesPerPixel);
			roll_[1] = snapped((x_ - from_.x) * degreesPerPixel);
			return;
		}
		if (lock_.kind == AxisLock::Kind::None)
		{
			angle_ = snapped(swept_);
			return;
		}
		const auto& camera = from_.view->camera;
		const auto axis = AxesNow()[static_cast<std::size_t>(lock_.axis)];
		const auto toward = camera.orthographic ? camera.Forward() : math::Normalized(pivot_ - camera.Position());
		const double facing = Dot(axis, toward);
		if (std::abs(facing) > 0.12)
		{
			angle_ = snapped(facing > 0.0 ? swept_ : -swept_);
			return;
		}
		// seen from its side, the front goes with the mouse
		const auto front = Cross(axis, -toward);
		const double rightward = Dot(front, camera.Right()), downward = -Dot(front, camera.Up());
		angle_ = snapped(((x_ - from_.x) * rightward + (y_ - from_.y) * downward) * degreesPerPixel);
	}

	Vector3d TransformOperation::Sides()
	{
		const auto axes = AxesNow();
		if (sides_ && sides_->first == axes)
			return sides_->second;
		Vector3d low{Box::Infinity, Box::Infinity, Box::Infinity}, high = -low;
		const auto add = [&](const Vector3d& point) {
			for (std::size_t k = 0; k < 3; ++k)
			{
				const double at = Dot(point - pivot_, axes[k]);
				low[k] = std::min(low[k], at);
				high[k] = std::max(high[k], at);
			}
		};
		if (edit_ && before_ && picked_)
		{
			const auto world = MatrixOf(placement_);
			for (std::uint32_t v = 0; v < picked_->vertices.size(); ++v)
			{
				const auto& at = before_->positions[v];
				if (picked_->vertices[v])
					add(VectorTransform(Vector3d{at.x, at.y, at.z}, world));
			}
		}
		for (std::size_t i = 0; i < std::min(objects_.size(), Few); ++i)
		{
			const auto own = OwnBoundsOf(*objects_[i]);
			const auto world = MatrixOf(objects_[i]->placement);
			for (int corner = 0; corner < 8 && !own.Empty(); ++corner)
				add(VectorTransform(own.Corner(corner), world));
		}
		Vector3d sides;
		for (std::size_t k = 0; k < 3; ++k)
			sides[k] = low[k] > high[k] ? 0.0 : high[k] >= -low[k] ? high[k] : low[k];
		sides_ = {axes, sides};
		return sides;
	}

	void TransformOperation::FollowScale(double grid, bool fine)
	{
		const auto& camera = from_.view->camera;
		const auto middle = PivotIn(*from_.view);
		double ax = from_.x - middle.x, ay = from_.y - middle.y, bx = x_ - middle.x, by = y_ - middle.y;
		if (held_ && lock_.kind == AxisLock::Kind::Axis)
		{
			// a handle goes along its axis
			const auto axis = AxesNow()[static_cast<std::size_t>(lock_.axis)];
			const double tx = Dot(axis, camera.Right()), ty = -Dot(axis, camera.Up()), length = std::hypot(tx, ty);
			if (length > 0.05)
			{
				const double a = (ax * tx + ay * ty) / length, b = (bx * tx + by * ty) / length;
				ax = a, bx = b, ay = by = 0.0;
			}
		}
		const double start = std::hypot(ax, ay);
		double factor = std::hypot(bx, by) / std::max(start, 1.0);
		if (ax * bx + ay * by < 0.0)
			factor = -factor;
		// right at the pivot a pixel would be too much
		if (constexpr double least = 8.0; start < least)
			factor = 1.0 + std::hypot(bx - ax, by - ay) / 64.0;

		values_ = One;
		const auto sides = grid > 0.0 && !individual_ ? Sides() : Vector3d{};
		const auto axes = AxesNow();
		// a side lands on the grid
		const auto snapped = [&](std::size_t axis) {
			const double side = sides[axis];
			if (std::abs(side) < 1.0e-6)
			{
				const double step = fine ? 0.01 : 0.1;
				return grid > 0.0 ? std::round(factor / step) * step : factor;
			}
			const double from = axes == WorldAxes ? pivot_[axis] : 0.0;
			double to = std::round((from + side * factor) / grid) * grid - from;
			// never flat
			if (std::abs(to) < 1.0e-6)
				to = std::copysign(grid, side * factor);
			return to / side;
		};
		if (lock_.kind == AxisLock::Kind::None)
		{
			const Vector3d size{std::abs(sides.x), std::abs(sides.y), std::abs(sides.z)};
			const double all = snapped(size.x >= size.y && size.x >= size.z ? 0 : size.y >= size.z ? 1 : 2);
			values_ = {all, all, all};
			return;
		}
		for (int axis = 0; axis < 3; ++axis)
		{
			if (lock_.Free(axis))
				values_[static_cast<std::size_t>(axis)] = snapped(static_cast<std::size_t>(axis));
		}
	}

	void TransformOperation::PickAxis(const Pointer& at)
	{
		const double mx = at.x - from_.x, my = at.y - from_.y, length = std::hypot(mx, my);
		if (length < 4.0)
			return;
		const auto axes = AxesNow();
		const auto& camera = from_.view->camera;
		const auto middle = PivotIn(*from_.view);
		double nearest = Box::Infinity;
		int best = 0;
		for (int axis = 0; axis < 3; ++axis)
		{
			const auto tip = camera.See(pivot_ + axes[static_cast<std::size_t>(axis)] * camera.UnitsPerPixel(from_.view->height), from_.view->height);
			const double tx = tip.x - middle.x, ty = tip.y - middle.y, size = std::hypot(tx, ty);
			// one that points at the eye can't be meant
			const double away = size > 0.05 ? std::abs(mx * ty - my * tx) / size : length;
			if (away < nearest)
			{
				nearest = away;
				best = axis;
			}
		}
		lock_.kind = at.shift ? AxisLock::Kind::Plane : AxisLock::Kind::Axis;
		lock_.axis = best;
		CountNumbers();
	}

	void TransformOperation::TakeNumbers()
	{
		if (!typed_.Any())
			return;
		std::size_t field = 0;
		switch (way_)
		{
		case Way::Move:
			for (int axis = 0; axis < 3; ++axis)
				values_[static_cast<std::size_t>(axis)] = lock_.Free(axis) ? typed_[field++].value_or(0.0) : 0.0;
			break;
		case Way::Rotate:
			angle_ = typed_[0].value_or(0.0);
			break;
		case Way::Trackball:
			roll_[0] = typed_[0].value_or(0.0);
			roll_[1] = typed_[1].value_or(0.0);
			break;
		case Way::Scale:
		{
			const double first = typed_[0].value_or(1.0);
			values_ = One;
			for (int axis = 0; axis < 3; ++axis)
			{
				if (lock_.Free(axis))
					values_[static_cast<std::size_t>(axis)] = lock_.kind == AxisLock::Kind::Plane ? typed_[field++].value_or(first) : first;
			}
			break;
		}
		case Way::Mirror:
			break;
		}
	}

	bool TransformOperation::TakeKey(const Key& key)
	{
		if (auto to = fixed_ ? AxisLock() : lock_; to.Take(key))
		{
			if (std::exchange(fixed_, std::nullopt))
				orientation_ = orientations::Global;
			lock_ = to;
			if (way_ == Way::Trackball)
				way_ = Way::Rotate;
			CountNumbers();
			return true;
		}
		if (key.name == "C" && !key.ctrl && !key.alt && !key.shift)
		{
			lock_ = {};
			CountNumbers();
			return true;
		}
		if (key.name == "Tab" && key.shift && !typed_.Any())
		{
			turnSnap_ = !turnSnap_;
			return true;
		}
		if (typed_.Take(key))
			return true;
		if (only_ || key.ctrl)
			return false;
		if (!key.shift && !key.alt)
		{
			const auto to = key.name == "G" ? Way::Move : key.name == "S" ? Way::Scale : key.name == "R" ? (way_ == Way::Rotate ? Way::Trackball : Way::Rotate) : way_;
			if (to != way_)
			{
				if (to == Way::Trackball)
					lock_ = {};
				Restart(to, last_);
				return true;
			}
		}
		if (!keep_ || !edit_)
			return false;
		if (key.name == "O" && key.shift)
			near_.falloff = static_cast<Proportional::Falloff>((static_cast<std::size_t>(near_.falloff) + 1) % Proportional::Names.size());
		else if (key.name == "O" && key.alt)
			near_.connected = !near_.connected;
		else if (key.name == "O")
			near_.on = !near_.on;
		else if (near_.on && (key.name == "Page Up" || key.name == "Page Down"))
			near_.size = std::clamp(near_.size * (key.name == "Page Up" ? 1.1 : 1.0 / 1.1), Proportional::Least, Proportional::Most);
		else
			return false;
		*keep_ = near_;
		return true;
	}

	Operation::Step TransformOperation::On(const Editor& editor, const OperationInput& input)
	{
		using Kind = OperationInput::Kind;
		using Button = OperationInput::Button;
		switch (input.kind)
		{
		case Kind::Press:
			if (input.button == Button::Right)
				return Step::Cancelled;
			if (input.button == Button::Middle)
			{
				if (input.at.alt || way_ == Way::Trackball)
					return Step::Pass;
				// again to let go of it
				picking_ = lock_.kind == AxisLock::Kind::None;
				lock_ = {};
				CountNumbers();
				break;
			}
			return input.button == Button::Left && !drag_ ? Step::Done : Step::Same;
		case Kind::Release:
			if (input.button == Button::Middle)
			{
				picking_ = false;
				return Step::Goes;
			}
			// one that wasn't dragged was only clicked
			return drag_ && input.button == Button::Left ? moved_ ? Step::Done : Step::Cancelled : Step::Same;
		case Kind::Wheel:
			if (!Spreads() || input.at.alt)
				return Step::Pass;
			near_.size = std::clamp(near_.size * std::pow(1.1, -input.notches), Proportional::Least, Proportional::Most);
			if (keep_)
				*keep_ = near_;
			break;
		case Kind::KeyUp:
			break;
		case Kind::Key:
			if (input.key.name == "Esc")
				return Step::Cancelled;
			if (input.key.name == "Enter" || input.key.name == "Space" || input.key.name == "Numpad Enter")
				return Step::Done;
			if (!TakeKey(input.key))
				return Step::Same;
			moved_ = true;
			break;
		case Kind::Move:
			moved_ = moved_ || std::hypot(input.at.x - from_.x, input.at.y - from_.y) >= 2.0;
			if (drag_ && !moved_)
				return Step::Same;
			break;
		}
		Follow(editor, input.at);
		return Step::Goes;
	}

	std::string TransformOperation::LockText() const
	{
		if (lock_.kind == AxisLock::Kind::None)
			return {};
		std::string axes = " ";
		if (const auto name = fixed_ ? std::string(orientations::Normal) : OrientationNow(); name != orientations::Global)
			axes += Lowered(name) + " ";
		return std::string(lock_.kind == AxisLock::Kind::Plane ? " locking" : " along") + axes + AxisNames[lock_.axis];
	}

	std::string TransformOperation::Status(const Editor&) const
	{
		std::string text;
		const auto number = [&](std::size_t field, double value, int decimals = 3) {
			const auto typed = typed_.Text(field);
			return typed.empty() ? NumberText(value, decimals) : typed;
		};
		const bool one = lock_.kind == AxisLock::Kind::Axis;
		std::size_t field = 0;
		switch (way_)
		{
		case Way::Move:
			for (int axis = 0; axis < 3; ++axis)
			{
				if (!lock_.Free(axis))
					continue;
				text += (text.empty() ? "" : "   ") + (one ? std::string("D: ") : std::string("D") + static_cast<char>('x' + axis) + ": ") + number(field++, values_[static_cast<std::size_t>(axis)]);
			}
			if (!one)
				text += "   (" + NumberText(Length(values_), 3) + ")";
			break;
		case Way::Rotate:
			text = "Rotation: " + number(0, angle_, 2) + "\u00b0";
			break;
		case Way::Trackball:
			text = "Trackball: " + number(0, roll_[0], 2) + "\u00b0 " + number(1, roll_[1], 2) + "\u00b0";
			break;
		case Way::Scale:
			text = "Scale:";
			for (int axis = 0; axis < 3; ++axis)
			{
				if (lock_.Free(axis) && (lock_.kind != AxisLock::Kind::None || axis == 0))
					text += " " + number(field++, values_[static_cast<std::size_t>(axis)]);
			}
			break;
		case Way::Mirror:
			text = "Mirror";
			break;
		}
		text += LockText();
		if (Spreads())
			text += std::string("   Proportional Size: ") + NumberText(near_.size, 2) + "   " + Proportional::Names[static_cast<std::size_t>(near_.falloff)];
		return text;
	}

	std::vector<Operation::Hint> TransformOperation::Hints() const
	{
		auto hints = Operation::Hints();
		hints.push_back({{}, "X Y Z", "Axis"});
		if (way_ != Way::Mirror)
			hints.push_back({{}, "Ctrl", "Snap"});
		return hints;
	}

	void TransformOperation::Draw(const Editor&, const ViewState& view, const MarkColors& colors, ViewShapes& shapes) const
	{
		if (!from_.view)
			return;
		const auto axes = AxesNow();
		for (int axis = 0; axis < 3; ++axis)
		{
			const auto k = static_cast<std::size_t>(axis);
			const bool picked = lock_.kind != AxisLock::Kind::None && (way_ == Way::Rotate ? axis == lock_.axis : lock_.Free(axis));
			if (!picked && !picking_)
				continue;
			const auto width = static_cast<float>((picked && picking_ ? 2.0 : 1.0) * view.scale);
			const auto line = [&](const Vector3d& at, const Vector3d& along) { shapes.over.push_back({at - along * Farthest, at + along * Farthest, colors.axes[axis], width}); };
			if (!Own() || objects_.size() > 64)
				line(pivot_, axes[k]);
			else
			{
				// each along its own
				for (const auto& object : objects_)
					line(object->placement.origin, AxesOf(object->placement)[k]);
			}
		}
		if (&view == from_.view && (way_ == Way::Rotate || way_ == Way::Scale) && !held_)
		{
			auto& line = shapes.flat.emplace_back();
			line.points = {PivotIn(view), {last_.x, last_.y}};
			line.color = colors.edge;
			line.width = static_cast<float>(view.scale);
			line.dashed = true;
		}
		if (!Spreads())
			return;
		const auto& camera = view.camera;
		const auto at = way_ == Way::Move ? pivot_ + MotionIn({pivot_, axes}).At().by : pivot_;
		if (!camera.orthographic && Dot(at - camera.Position(), camera.Forward()) < 1.0)
			return;
		FlatLine ring;
		for (int i = 0; i < 64; ++i)
		{
			const auto [sine, cosine] = SinCos(i * 360.0 / 64.0);
			const auto seen = camera.See(at + camera.Right() * (near_.size * cosine) + camera.Up() * (near_.size * sine), view.height);
			ring.points.push_back({seen.x, seen.y});
		}
		ring.closed = true;
		ring.color = 0x90000000;
		ring.width = static_cast<float>(3.0 * view.scale);
		shapes.flat.push_back(ring);
		ring.color = 0xffe0e0e0;
		ring.width = static_cast<float>(view.scale);
		shapes.flat.push_back(std::move(ring));
	}

	std::vector<PropertyRow> TransformOperation::Settings(const Editor& editor, Changed changed)
	{
		std::vector<PropertyRow> rows;
		const auto add = [&](std::string label, Property property) -> Property& {
			auto& row = rows.emplace_back();
			row.label = std::move(label);
			row.fields.push_back(std::move(property));
			return row.fields.back();
		};
		const auto number = [&](std::string label, double value, double step, std::function<void(double)> set) -> Property& {
			Property property;
			property.kind = Property::Kind::Number;
			property.value = value;
			property.step = step;
			property.atRight = true;
			property.min = -2.0 * Farthest;
			property.max = 2.0 * Farthest;
			property.set = [set = std::move(set), changed](const Value& to, bool again) {
				set(std::get<double>(to));
				changed(again);
			};
			return add(std::move(label), std::move(property));
		};
		const auto choice = [&](std::string label, Property::Kind kind, std::vector<Choice> choices, std::string value, std::function<void(const std::string&)> set) {
			Property property;
			property.kind = kind;
			property.choices = std::move(choices);
			property.value = std::move(value);
			property.set = [set = std::move(set), changed](const Value& to, bool) {
				set(std::get<std::string>(to));
				changed(false);
			};
			add(std::move(label), std::move(property));
		};

		const bool free = lock_.kind == AxisLock::Kind::None;
		if (way_ == Way::Move || way_ == Way::Scale)
		{
			const bool move = way_ == Way::Move;
			for (int axis = 0; axis < 3; ++axis)
			{
				auto& property = number(axis ? AxisNames[axis] : move ? "Move X" : "Scale X", values_[static_cast<std::size_t>(axis)], !move ? 0.01 : editor.snap ? editor.grid : 1.0,
					[this, axis](double to) { values_[static_cast<std::size_t>(axis)] = to; });
				property.wholeSteps = move && editor.snap;
			}
		}
		else if (way_ == Way::Rotate)
			number("Angle", angle_, 1.0, [this](double to) { angle_ = to; }).unit = "\u00b0";
		else if (way_ == Way::Trackball)
		{
			for (int i = 0; i < 2; ++i)
				number(i ? "Y" : "Angle X", roll_[i], 1.0, [this, i](double to) { roll_[i] = to; }).unit = "\u00b0";
		}
		if (way_ == Way::Rotate || way_ == Way::Mirror)
		{
			choice("Axis", Property::Kind::Buttons, {{"0", "X"}, {"1", "Y"}, {"2", "Z"}}, free ? std::string() : std::to_string(lock_.axis), [this](const std::string& to) {
				lock_.kind = AxisLock::Kind::Axis;
				lock_.axis = to.empty() ? 0 : to[0] - '0';
			});
		}
		if (way_ != Way::Trackball && !fixed_)
		{
			std::vector<Choice> choices;
			for (const auto* name : {orientations::Global, orientations::Local, orientations::Normal, orientations::View})
				choices.push_back({name, name});
			choice("Orientation", Property::Kind::Choice, std::move(choices), way_ == Way::Rotate && free ? orientations::View : OrientationNow(), [this](const std::string& to) {
				orientation_ = to;
				lock_.local = false;
				sides_.reset();
				if (to == orientations::Normal && !normal_ && base_ && parts_)
					normal_ = NormalOf(*base_, *parts_, placement_);
			});
		}
		if (keep_ && edit_ && !copies_ && way_ != Way::Mirror)
		{
			std::vector<Choice> falloffs{{"None", "None"}};
			for (const auto* name : Proportional::Names)
				falloffs.push_back({name, name});
			choice("Falloff", Property::Kind::Choice, std::move(falloffs), near_.on ? Proportional::Names[static_cast<std::size_t>(near_.falloff)] : "None", [this](const std::string& to) {
				const auto found = std::ranges::find(Proportional::Names, to);
				near_.on = found != Proportional::Names.end();
				if (near_.on)
					near_.falloff = static_cast<Proportional::Falloff>(found - Proportional::Names.begin());
			});
			if (near_.on)
			{
				auto& size = number("Size", near_.size, 8.0, [this](double to) { near_.size = to; });
				size.min = Proportional::Least;
				size.max = Proportional::Most;
				Property connected;
				connected.kind = Property::Kind::Check;
				connected.value = near_.connected;
				connected.set = [this, changed](const Value& to, bool) {
					near_.connected = std::get<bool>(to);
					changed(false);
				};
				add("Connected", std::move(connected));
			}
		}
		return rows;
	}

	MeshPtr MoveParts(const hammermesh::MeshData& mesh, const MeshParts& parts, const Placement& placement, const Motion& motion, bool lock)
	{
		const auto world = MatrixOf(placement);
		const auto affine = Into(motion.At(), world, InverseOf(placement));
		auto moved = std::make_shared<hammermesh::MeshData>(mesh);
		MoveVertices(*moved, parts.Vertices(), [&](std::size_t, const Vector3d& at) { return affine.Of(at); });
		std::vector<std::uint32_t> whole;
		for (std::uint32_t face = 0; face < mesh.FaceCount(); ++face)
		{
			if (IsWhole(mesh, parts, face))
				whole.push_back(face);
		}
		MoveTexture(*moved, mesh, whole, affine.Matrix(), world, lock);
		return moved;
	}

	MoveOperation::MoveOperation(const Vector3d& by, bool local) : MoveOperation()
	{
		values_ = by;
		SetOrientation(local ? orientations::Local : orientations::Global);
	}

	Vector3d MoveOperation::World() const
	{
		const auto axes = AxesNow();
		return axes == WorldAxes ? values_ : axes[0] * values_.x + axes[1] * values_.y + axes[2] * values_.z;
	}
}
