#include "editor_qt/logic/make_view.h"

#include "editor_qt/logic/numbers.h"

#include <algorithm>
#include <cmath>

namespace gmx::editor
{
	using math::Vector3d;

	bool Snaps(const Editor& editor, const Pointer& at)
	{
		return editor.snap != at.ctrl;
	}

	double Snapped(double value, double grid)
	{
		return std::round(value / grid) * grid;
	}

	std::size_t MainAxis(const Vector3d& along)
	{
		std::size_t main = 2;
		for (const std::size_t axis : {std::size_t(0), std::size_t(1)})
		{
			if (std::abs(along[axis]) > std::abs(along[main]) * (1.0 + 1.0e-9))
				main = axis;
		}
		return main;
	}

	std::optional<SideAxes> SideAxesOf(const Camera& camera)
	{
		if (!camera.orthographic || !camera.LooksFrom())
			return std::nullopt;
		return SideAxes{MainAxis(camera.Right()), MainAxis(camera.Up()), MainAxis(camera.Forward())};
	}

	Picked SurfaceAt(const Editor& editor, const Pointer& at, Id only)
	{
		if (!at.view)
			return {};
		const auto& camera = at.view->camera;
		const auto ray = camera.RayAt(at.x, at.y, at.view->height);
		PickChoice choice;
		choice.backs = false;
		choice.slope = 0.0;
		if (only)
		{
			auto hit = PickOn(editor.Shown(only), ray, choice);
			return hit ? std::move(*hit) : Picked{};
		}
		choice.locked = true;
		choice.skip = [](const Object& object) {
			return IsTrigger(object) || std::holds_alternative<std::monostate>(object.shape) || std::holds_alternative<CurvePtr>(object.shape) || std::holds_alternative<PlantsPtr>(object.shape);
		};
		return Pick(editor.Map(), editor.Places(), ray, choice);
	}

	std::optional<Vector3d> OnPlane(const Pointer& at, const Vector3d& point, const Vector3d& normal)
	{
		const auto ray = at.view->camera.RayAt(at.x, at.y, at.view->height);
		const double facing = Dot(ray.along, normal), along = Dot(point - ray.from, normal) / facing;
		if (std::abs(facing) < 1.0e-6 || !(along > 0.0))
			return std::nullopt;
		const auto on = ray.At(along);
		return std::max({std::abs(on.x), std::abs(on.y), std::abs(on.z)}) <= FarthestPlace ? std::optional(on) : std::nullopt;
	}

	Spot SpotToAdd(const Editor& editor)
	{
		const auto& view = *editor.view;
		const auto seen = view.camera.See(editor.cursor, view.height);
		const bool ahead = view.camera.orthographic || seen.depth > 1.0;
		if (editor.cursor != Vector3d{} && ahead && std::abs(seen.x) <= view.width * 0.5 && std::abs(seen.y) <= view.height * 0.5)
			return {editor.cursor};
		Pointer middle;
		middle.view = editor.view;
		return SpotAt(editor, middle);
	}

	Vector3d SnappedOn(const Vector3d& point, const Vector3d& normal, double grid)
	{
		const auto through = MainAxis(normal);
		auto snapped = point;
		double off = 0.0;
		for (std::size_t axis = 0; axis < 3; ++axis)
		{
			if (axis == through)
				continue;
			snapped[axis] = Snapped(point[axis], grid);
			off += (snapped[axis] - point[axis]) * normal[axis];
		}
		if (std::abs(normal[through]) < 0.99999)
			snapped[through] -= off / normal[through];
		return snapped;
	}

	Spot SpotAt(const Editor& editor, const Pointer& at, const Vector3d& depth)
	{
		const auto& camera = at.view->camera;
		const bool snaps = Snaps(editor, at);
		if (const auto side = SideAxesOf(camera))
		{
			const auto ray = camera.RayAt(at.x, at.y, at.view->height);
			Spot spot{depth, -camera.Forward()};
			for (const auto axis : {side->across, side->up})
				spot.point[axis] = snaps ? Snapped(ray.from[axis], editor.grid) : ray.from[axis];
			return spot;
		}
		if (auto hit = SurfaceAt(editor, at); hit.object)
		{
			// a ray comes out a little beside it
			constexpr double fine = 1024.0;
			auto& through = hit.point[MainAxis(hit.normal)];
			if (const double whole = std::round(through * fine) / fine; std::abs(through - whole) < 1.0e-6)
				through = whole;
			return {snaps ? SnappedOn(hit.point, hit.normal, editor.grid) : hit.point, hit.normal};
		}
		Spot spot;
		if (const auto ground = OnPlane(at, {}, {0.0, 0.0, 1.0}))
			spot.point = *ground;
		else
			spot.point = OnPlane(at, camera.target, camera.Forward()).value_or(camera.target);
		if (snaps)
			spot.point = {Snapped(spot.point.x, editor.grid), Snapped(spot.point.y, editor.grid), Snapped(spot.point.z, editor.grid)};
		return spot;
	}

	double AlongAxis(const Pointer& from, const Pointer& to, const Vector3d& point, const Vector3d& axis)
	{
		const auto& camera = from.view->camera;
		const int height = from.view->height;
		// across the axis, as straight at the eye as it gets
		const auto forward = camera.orthographic ? camera.Forward() : Normalized(point - camera.Position());
		const auto normal = forward - axis * Dot(forward, axis);
		const double size = Length(normal);
		if (size < 0.05)
			return -(to.y - from.y) * camera.UnitsPerPixel(height);
		const auto at = [&](const Pointer& mouse) {
			const auto ray = camera.RayAt(mouse.x, mouse.y, height);
			const double facing = Dot(ray.along, normal / size);
			return Dot(ray.At(Dot(point - ray.from, normal / size) / std::max(facing, 0.01)), axis);
		};
		return at(to) - at(from);
	}

	std::string SizeText(const Vector3d& size)
	{
		return NumberText(size.x, 3) + " x " + NumberText(size.y, 3) + " x " + NumberText(size.z, 3);
	}

	namespace
	{
		constexpr double Near = 1.0;

		double DepthOf(const Camera& camera, const Vector3d& point)
		{
			return camera.orthographic ? Near + 1.0 : Dot(point - camera.Position(), camera.Forward());
		}
	}

	std::optional<Sketch::Point> Sketch::At(const Vector3d& point) const
	{
		if (DepthOf(view_.camera, point) < Near)
			return std::nullopt;
		const auto seen = view_.camera.See(point, view_.height);
		return Point{seen.x, seen.y};
	}

	void Sketch::Line(const Vector3d& from, const Vector3d& to, ShapeColor color, float width, bool dashed)
	{
		auto a = from, b = to;
		const double da = DepthOf(view_.camera, a) - Near, db = DepthOf(view_.camera, b) - Near;
		if (da < 0.0 && db < 0.0)
			return;
		if (da < 0.0)
			a = a + (b - a) * (da / (da - db));
		else if (db < 0.0)
			b = b + (a - b) * (db / (db - da));
		const auto seenA = view_.camera.See(a, view_.height), seenB = view_.camera.See(b, view_.height);
		Line(Point{seenA.x, seenA.y}, Point{seenB.x, seenB.y}, color, width, dashed);
	}

	void Sketch::Line(Point from, Point to, ShapeColor color, float width, bool dashed)
	{
		// only what's in the view: one that goes on for long takes long to dash
		const double x = view_.width / 2.0 + 16.0, y = view_.height / 2.0 + 16.0, dx = to.x - from.x, dy = to.y - from.y;
		double enter = 0.0, leave = 1.0;
		for (const auto& [by, room] : {std::pair(-dx, from.x + x), std::pair(dx, x - from.x), std::pair(-dy, from.y + y), std::pair(dy, y - from.y)})
		{
			if (by == 0.0 && room < 0.0)
				return;
			if (by < 0.0)
				enter = std::max(enter, room / by);
			else if (by > 0.0)
				leave = std::min(leave, room / by);
		}
		if (!(enter <= leave))
			return;
		FlatLine line;
		line.points = {{from.x + dx * enter, from.y + dy * enter}, {from.x + dx * leave, from.y + dy * leave}};
		line.color = color;
		line.width = width;
		line.dashed = dashed;
		shapes_.flat.push_back(std::move(line));
	}

	void Sketch::Fill(std::span<const Vector3d> corners, ShapeColor color)
	{
		const double x = view_.width / 2.0 + 16.0, y = view_.height / 2.0 + 16.0;
		std::vector<Vector3d> inside;
		for (std::size_t i = 0; i < corners.size(); ++i)
		{
			const auto &a = corners[i], &b = corners[(i + 1) % corners.size()];
			const double da = DepthOf(view_.camera, a) - Near, db = DepthOf(view_.camera, b) - Near;
			if (da >= 0.0)
				inside.push_back(a);
			if ((da < 0.0) != (db < 0.0))
				inside.push_back(a + (b - a) * (da / (da - db)));
		}
		std::vector<Point> points;
		for (const auto& corner : inside)
		{
			const auto seen = view_.camera.See(corner, view_.height);
			points.push_back({seen.x, seen.y});
		}
		// left, right, top and bottom
		for (const auto& [which, sign, most] : {std::tuple(&Point::x, -1.0, x), std::tuple(&Point::x, 1.0, x), std::tuple(&Point::y, -1.0, y), std::tuple(&Point::y, 1.0, y)})
		{
			std::vector<Point> cut;
			for (std::size_t i = 0; i < points.size(); ++i)
			{
				const auto &a = points[i], &b = points[(i + 1) % points.size()];
				const double da = most - sign * a.*which, db = most - sign * b.*which;
				if (da >= 0.0)
					cut.push_back(a);
				if ((da < 0.0) != (db < 0.0))
					cut.push_back({a.x + (b.x - a.x) * (da / (da - db)), a.y + (b.y - a.y) * (da / (da - db))});
			}
			points = std::move(cut);
		}
		if (points.size() < 3)
			return;
		FlatLine shape;
		shape.points = std::move(points);
		shape.closed = true;
		shape.fill = color;
		shapes_.flat.push_back(std::move(shape));
	}

	void Sketch::Square(const Point& at, ShapeColor line, ShapeColor fill)
	{
		const double half = HandleSize / 2.0, x = std::round(at.x), y = std::round(at.y);
		FlatLine square;
		square.points = {{x - half, y - half}, {x + half, y - half}, {x + half, y + half}, {x - half, y + half}};
		square.closed = true;
		square.color = line;
		square.fill = fill;
		shapes_.flat.push_back(std::move(square));
	}

	void Sketch::Tag(const Point& at, std::string text)
	{
		shapes_.texts.push_back({at.x, at.y, std::move(text), true});
	}

	void Sketch::Tag(const Vector3d& at, std::string text)
	{
		if (const auto place = At(at))
			Tag(*place, std::move(text));
	}

	bool Sketch::Over(const Pointer& mouse, const Point& at)
	{
		constexpr double reach = HandleSize;
		return std::abs(mouse.x - at.x) <= reach && std::abs(mouse.y - at.y) <= reach;
	}

	Operation::Step DragStep(const OperationInput& input)
	{
		using Kind = OperationInput::Kind;
		using Button = OperationInput::Button;
		using Step = Operation::Step;
		switch (input.kind)
		{
		case Kind::Move:
			return Step::Goes;
		case Kind::Press:
			return input.button == Button::Right ? Step::Cancelled : Step::Pass;
		case Kind::Release:
			return input.button == Button::Left ? Step::Done : Step::Same;
		case Kind::Key:
			return input.key.name == "Esc" ? Step::Cancelled : Step::Same;
		case Kind::KeyUp:
			return Step::Same;
		case Kind::Wheel:
			break;
		}
		return Step::Pass;
	}

	ToolDrag::~ToolDrag()
	{
		if (!done_ && does_.cancel)
			does_.cancel();
	}

	bool ToolDrag::Begin(const Editor&, const Pointer& at, bool drag)
	{
		if (at.view && drag)
			does_.move(at);
		return at.view && drag;
	}

	Operation::Step ToolDrag::On(const Editor&, const OperationInput& input)
	{
		const auto step = DragStep(input);
		if (step == Step::Goes)
			does_.move(input.at);
		return step;
	}

	void ToolDrag::Draw(const Editor& editor, const ViewState& view, const MarkColors& colors, ViewShapes& shapes) const
	{
		if (does_.shown)
			does_.shown->Draw(editor, view, colors, shapes);
	}

	Property NumberSetting(std::string name, double value, double step, double low, double high, std::function<void(double, bool)> set)
	{
		Property number;
		number.kind = Property::Kind::Number;
		number.name = std::move(name);
		number.value = value;
		number.step = step;
		number.min = low;
		number.max = high;
		number.atRight = true;
		number.set = [set = std::move(set)](const Value& to, bool again) { set(std::get<double>(to), again); };
		return number;
	}

	PropertyRow VectorSetting(std::string label, const Vector3d& value, double step, bool wholeSteps, double low, std::function<void(const Vector3d&, bool)> set)
	{
		constexpr const char* names[] = {"X", "Y", "Z"};
		PropertyRow row;
		row.label = std::move(label);
		row.form = PropertyRow::Form::Stack;
		for (std::size_t axis = 0; axis < 3; ++axis)
		{
			row.fields.push_back(NumberSetting(names[axis], value[axis], step, low, FarthestPlace, [value, axis, set](double to, bool again) {
				auto changed = value;
				changed[axis] = to;
				set(changed, again);
			}));
			row.fields.back().wholeSteps = wholeSteps;
		}
		return row;
	}

	Property ChoiceSetting(std::vector<Choice> choices, std::string value, std::function<void(const std::string&)> set)
	{
		Property choice;
		choice.kind = Property::Kind::Choice;
		choice.choices = std::move(choices);
		choice.value = std::move(value);
		choice.set = [set = std::move(set)](const Value& to, bool) { set(std::get<std::string>(to)); };
		return choice;
	}

	Property ClassSetting(std::vector<Choice> choices, std::string value, std::function<void(const std::string&)> set)
	{
		auto setting = ChoiceSetting(std::move(choices), std::move(value), std::move(set));
		setting.typed = true;
		return setting;
	}

	PropertyRow SettingRow(std::string label, Property property)
	{
		PropertyRow row;
		row.label = std::move(label);
		row.fields.push_back(std::move(property));
		return row;
	}
}
