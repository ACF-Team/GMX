#include "editor_qt/logic/gizmo.h"

#include "editor/bounds.h"
#include "editor/pick.h"
#include "editor_qt/logic/object_tree.h"
#include "editor_qt/logic/transform.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace gmx::editor
{
	using math::Vector3d;
	using Way = TransformOperation::Way;

	namespace
	{
		// in pixels
		constexpr double Length_ = 90.0;
		constexpr double Tip = 15.0;
		constexpr double TipWidth = 5.0;
		constexpr double Boxed = 5.0;
		constexpr double Middle = 9.0;
		constexpr double Outer = 104.0;
		constexpr double PlaneFrom = 30.0;
		constexpr double PlaneTo = 44.0;
		constexpr double Near = 8.0;

		std::optional<Way> WayOf(const std::string& tool)
		{
			if (tool == "tool.move")
				return Way::Move;
			if (tool == "tool.rotate")
				return Way::Rotate;
			if (tool == "tool.scale")
				return Way::Scale;
			return std::nullopt;
		}

		double ToLine(const FlatLine::Point& at, const FlatLine::Point& a, const FlatLine::Point& b)
		{
			const double x = b.x - a.x, y = b.y - a.y, length = x * x + y * y;
			const double t = length > 0.0 ? std::clamp(((at.x - a.x) * x + (at.y - a.y) * y) / length, 0.0, 1.0) : 0.0;
			return std::hypot(at.x - a.x - x * t, at.y - a.y - y * t);
		}

		double ToLines(const FlatLine::Point& at, const std::vector<FlatLine::Point>& points)
		{
			double nearest = Box::Infinity;
			for (std::size_t i = 1; i < points.size(); ++i)
				nearest = std::min(nearest, ToLine(at, points[i - 1], points[i]));
			return nearest;
		}

		bool Inside(const FlatLine::Point& at, const std::vector<FlatLine::Point>& points)
		{
			bool in = false;
			for (std::size_t i = 0, last = points.size() - 1; i < points.size(); last = i++)
			{
				const auto &a = points[i], &b = points[last];
				if ((a.y > at.y) != (b.y > at.y) && at.x < (b.x - a.x) * (at.y - a.y) / (b.y - a.y) + a.x)
					in = !in;
			}
			return in;
		}

		std::vector<FlatLine::Point> Round(const FlatLine::Point& middle, double radius)
		{
			std::vector<FlatLine::Point> points;
			for (int i = 0; i < 48; ++i)
			{
				const auto [sine, cosine] = SinCos(i * 7.5);
				points.push_back({middle.x + cosine * radius, middle.y + sine * radius});
			}
			return points;
		}

		ShapeColor Faded(ShapeColor color, double by)
		{
			return (color & 0x00ffffffu) | static_cast<ShapeColor>(std::clamp((color >> 24) * by, 0.0, 255.0)) << 24;
		}

		/// Half way to white
		ShapeColor Lighter(ShapeColor color)
		{
			return (color & 0xff000000u) | (0x7f7f7fu + ((color & 0x00fefefeu) >> 1));
		}
	}

	std::vector<Gizmo::Placed> Gizmo::Place(const Editor& editor, const ViewState& view) const
	{
		using Kind = Handle::Kind;
		std::vector<Placed> placed;
		const auto way = WayOf(editor.tool);
		const auto frame = way && editor.mode != Mode::Sculpt ? frame_.Of(editor, view) : std::nullopt;
		if (!frame)
			return placed;
		const auto& camera = view.camera;
		const auto seen = camera.See(frame->pivot, view.height);
		if (!camera.orthographic && seen.depth < 1.0)
			return placed;
		const auto toEye = camera.orthographic ? -camera.Forward() : math::Normalized(camera.Position() - frame->pivot);
		const FlatLine::Point middle{seen.x, seen.y};
		// without perspective, for the same shape anywhere in the view
		const auto at = [&](const Vector3d& from) {
			const auto by = from * view.scale;
			return FlatLine::Point{middle.x + Dot(by, camera.Right()), middle.y - Dot(by, camera.Up())};
		};
		for (int axis = 0; axis < 3; ++axis)
		{
			const auto k = static_cast<std::size_t>(axis);
			const auto& along = frame->axes[k];
			const auto &a = frame->axes[(k + 1) % 3], &b = frame->axes[(k + 2) % 3];
			const double facing = std::abs(Dot(along, toEye));
			if (*way == Way::Rotate)
			{
				Placed ring{{Kind::Ring, axis}, {}, -facing, 1.0};
				// the half that's this side
				auto right = Cross(along, toEye);
				const double size = Length(right);
				const bool whole = size < 0.02;
				right = whole ? a : right / size;
				const auto front = whole ? b : Cross(right, along);
				const double from = Dot(front, toEye) < 0.0 && !whole ? 180.0 : 0.0;
				for (int i = 0; i <= 48; ++i)
				{
					const auto [sine, cosine] = SinCos(from + i * (whole ? 7.5 : 3.75));
					ring.points.push_back(at((right * cosine + front * sine) * Length_));
				}
				placed.push_back(std::move(ring));
				continue;
			}
			// one that points at the eye only gets in the way
			const double shows = std::clamp((0.995 - facing) / 0.025, 0.0, 1.0);
			if (shows > 0.0)
				placed.push_back({{*way == Way::Move ? Kind::Arrow : Kind::Box, axis}, {at(along * Middle), at(along * Length_)}, -Dot(along, toEye) * Length_, shows});
			if (const double flat = std::clamp((facing - 0.12) / 0.15, 0.0, 1.0); flat > 0.0)
			{
				placed.push_back({{Kind::Plane, axis}, {at(a * PlaneFrom + b * PlaneFrom), at(a * PlaneTo + b * PlaneFrom), at(a * PlaneTo + b * PlaneTo), at(a * PlaneFrom + b * PlaneTo)},
					-Dot(a + b, toEye) * PlaneFrom, flat});
			}
		}
		std::ranges::stable_sort(placed, std::ranges::greater(), &Placed::depth);
		placed.push_back({{Kind::Circle, 0}, Round(middle, (*way == Way::Move ? Middle : Outer) * view.scale), 0.0, 1.0});
		return placed;
	}

	void Gizmo::Draw(const Editor& editor, const ViewState& view, const MarkColors& colors, ViewShapes& shapes) const
	{
		using Kind = Handle::Kind;
		const double scale = view.scale;
		for (auto& each : Place(editor, view))
		{
			const auto [kind, axis] = each.handle;
			const bool hot = hotIn_ == &view && hot_ == each.handle;
			const auto color = Faded(hot ? Lighter(colors.axes[axis]) : colors.axes[axis], each.shows);
			const auto width = static_cast<float>((hot ? 3.0 : 2.0) * scale);
			if (kind == Kind::Circle)
			{
				// a dark one around it, to be seen on anything
				shapes.flat.push_back({each.points, 0x60000000, width + static_cast<float>(1.5 * scale), true, false, 0});
				shapes.flat.push_back({std::move(each.points), 0xffffffff, width, true, false, 0});
			}
			else if (kind == Kind::Ring)
				shapes.flat.push_back({std::move(each.points), color, width, false, false, 0});
			else if (kind == Kind::Plane)
				shapes.flat.push_back({std::move(each.points), color, static_cast<float>(scale), true, false, Faded(color, hot ? 0.8 : 0.4)});
			else
			{
				const auto from = each.points[0], to = each.points[1];
				const double length = std::max(std::hypot(to.x - from.x, to.y - from.y), 1.0e-6);
				const double x = (to.x - from.x) / length, y = (to.y - from.y) / length;
				if (kind == Kind::Box)
				{
					shapes.flat.push_back({{from, to}, color, width, false, false, 0});
					const double r = Boxed * scale;
					shapes.flat.push_back({{{to.x - r, to.y - r}, {to.x + r, to.y - r}, {to.x + r, to.y + r}, {to.x - r, to.y + r}}, 0, 0.0f, true, false, color});
					continue;
				}
				const double tip = std::min(Tip * scale, length), wide = TipWidth * scale;
				const FlatLine::Point neck{to.x - x * tip, to.y - y * tip};
				shapes.flat.push_back({{from, neck}, color, width, false, false, 0});
				shapes.flat.push_back({{to, {neck.x - y * wide, neck.y + x * wide}, {neck.x + y * wide, neck.y - x * wide}}, 0, 0.0f, true, false, color});
			}
		}
	}

	std::optional<Gizmo::Handle> Gizmo::At(const Editor& editor, const Pointer& at) const
	{
		using Kind = Handle::Kind;
		if (!at.view || at.alt)
			return std::nullopt;
		const FlatLine::Point mouse{at.x, at.y};
		const double near = Near * at.view->scale;
		std::optional<Handle> found;
		double nearest = Box::Infinity;
		auto placed = Place(editor, *at.view);
		// the near ones first
		for (auto each = placed.rbegin(); each != placed.rend(); ++each)
		{
			if (each->shows < 0.3)
				continue;
			double away = Box::Infinity;
			if (each->handle.kind == Kind::Plane)
				away = Inside(mouse, each->points) ? 0.0 : Box::Infinity;
			else if (each->handle.kind == Kind::Circle)
			{
				each->points.push_back(each->points.front());
				// a small one's middle is it too
				away = editor.tool == "tool.move" && Inside(mouse, each->points) ? 0.0 : ToLines(mouse, each->points);
			}
			else
				away = ToLines(mouse, each->points);
			if (away <= near && away < nearest)
			{
				nearest = away;
				found = each->handle;
			}
		}
		return found;
	}

	bool Gizmo::Hover(const Editor& editor, const Pointer& at)
	{
		hot_ = At(editor, at);
		hotIn_ = hot_ ? at.view : nullptr;
		return hot_.has_value();
	}

	OperationPtr Gizmo::Grab(const Editor& editor, const Pointer& at)
	{
		using Kind = Handle::Kind;
		const auto way = WayOf(editor.tool);
		const auto handle = way ? At(editor, at) : std::nullopt;
		if (!handle)
			return nullptr;
		auto operation = std::make_unique<TransformOperation>(*way);
		AxisLock lock;
		if (handle->kind != Kind::Circle)
			lock = {handle->kind == Kind::Plane ? AxisLock::Kind::Plane : AxisLock::Kind::Axis, handle->axis, false};
		operation->Hold(lock);
		operation->Use(near_);
		return operation;
	}

	void DrawCursor(const Editor& editor, const ViewState& view, ViewShapes& shapes)
	{
		const auto& camera = view.camera;
		const auto seen = camera.See(editor.cursor, view.height);
		if ((!camera.orthographic && seen.depth < 1.0) || std::abs(seen.x) > view.width || std::abs(seen.y) > view.height)
			return;
		const double scale = view.scale, radius = 9.0 * scale;
		constexpr int parts = 16, steps = 3;
		for (int part = 0; part < parts; ++part)
		{
			FlatLine line;
			for (int i = 0; i <= steps; ++i)
			{
				const auto [sine, cosine] = SinCos((part * steps + i) * 360.0 / (parts * steps));
				line.points.push_back({seen.x + cosine * radius, seen.y + sine * radius});
			}
			line.color = part % 2 ? 0xffffffff : 0xffff2020;
			line.width = static_cast<float>(1.5 * scale);
			shapes.flat.push_back(std::move(line));
		}
		// along the world's axes
		for (const auto& axis : WorldAxes)
		{
			const double x = Dot(axis, camera.Right()), y = -Dot(axis, camera.Up());
			for (const double side : {-1.0, 1.0})
			{
				const double from = side * 5.0 * scale, to = side * 18.0 * scale;
				shapes.flat.push_back({{{seen.x + x * from, seen.y + y * from}, {seen.x + x * to, seen.y + y * to}}, 0xd0000000, static_cast<float>(scale), false, false, 0});
			}
		}
	}

	void PlaceCursor(Editor& editor, const Pointer& at)
	{
		if (!at.view)
			return;
		const auto& camera = at.view->camera;
		const auto ray = camera.RayAt(at.x, at.y, at.view->height);
		PickChoice choice;
		choice.locked = true;
		choice.backs = false;
		choice.slope = 0.0;
		choice.skip = [](const Object& object) { return IsTrigger(object); };
		const auto forward = camera.Forward();
		if (const auto hit = Pick(editor.Map(), editor.Places(), ray, choice); hit.object && hit.along > 0.0)
			editor.cursor = hit.point;
		else
		{
			double depth = Dot(editor.cursor - camera.Position(), forward);
			if (!camera.orthographic && depth < 1.0)
				depth = camera.distance;
			editor.cursor = ray.At((depth + Dot(camera.Position() - ray.from, forward)) / Dot(ray.along, forward));
		}
		editor.Tell(Editor::What::View);
	}
}
