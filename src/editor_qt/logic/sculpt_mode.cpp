#include "editor_qt/logic/sculpt_mode.h"

#include "editor/bounds.h"
#include "editor/subdivide.h"
#include "editor_qt/logic/editor.h"
#include "editor_qt/logic/menus.h"
#include "editor_qt/logic/numbers.h"
#include "editor_qt/logic/view_picture.h"
#include "gmx/math/transform.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <sstream>
#include <utility>

namespace gmx::editor
{
	using math::Vector3d;

	namespace
	{
		/// Blender's red, by how much it shows
		constexpr ShapeColor Red(double alpha)
		{
			return static_cast<ShapeColor>(alpha * 255.0) << 24 | 0xff6363;
		}

		/// Of the circles that show the strength, in pixels: the outer one, and the inner one when it's 1
		constexpr double StrengthMost = 200.0, StrengthLeast = 35.0;
		/// What subdividing goes up to
		constexpr std::size_t MostCorners = 32'000'000;

		FlatLine Round(double x, double y, double radius, ShapeColor color, float width)
		{
			FlatLine line;
			line.closed = true;
			line.color = color;
			line.width = width;
			const int count = std::clamp(static_cast<int>(radius), 24, 96);
			for (int i = 0; i < count; ++i)
			{
				const double angle = 2.0 * std::numbers::pi * i / count;
				line.points.push_back({x + std::cos(angle) * radius, y + std::sin(angle) * radius});
			}
			return line;
		}

		FlatLine Dot_(double x, double y, double radius, ShapeColor color)
		{
			auto dot = Round(x, y, radius, 0, 0.0f);
			dot.fill = color;
			return dot;
		}

		/// Lying on the surface
		void AddCircle(ViewShapes& shapes, const ViewState& view, const Vector3d& at, const Vector3d& normal, double radius, double strength)
		{
			const auto& camera = view.camera;
			const auto side = math::Normalized(math::Cross(normal, std::abs(normal.z) < 0.9 ? Vector3d{0, 0, 1} : Vector3d{1, 0, 0})), other = math::Cross(normal, side);
			const auto seen = [&](const Vector3d& place) { return camera.See(place, view.height); };
			const auto ring = [&](double size, ShapeColor color, float width) {
				FlatLine line;
				line.color = color;
				line.width = width;
				line.closed = true;
				constexpr int count = 80;
				for (int i = 0; i < count; ++i)
				{
					const double angle = 2.0 * std::numbers::pi * i / count;
					const auto point = seen(at + (side * std::cos(angle) + other * std::sin(angle)) * size);
					if (!camera.orthographic && point.depth < 1.0)
						return;
					line.points.push_back({point.x, point.y});
				}
				shapes.flat.push_back(std::move(line));
			};
			ring(radius, Red(0.9), 2.0f);
			if (strength > 0.0)
				ring(radius * std::min(strength, 1.0), Red(0.45), 1.0f);
			const auto middle = seen(at), up = seen(at + normal * (radius * 0.2));
			if (!camera.orthographic && (middle.depth < 1.0 || up.depth < 1.0))
				return;
			shapes.flat.push_back({{{middle.x, middle.y}, {up.x, up.y}}, Red(0.9), 2.0f});
			shapes.flat.push_back(Dot_(middle.x, middle.y, 3.0, Red(0.9)));
		}

		/// The ray in the mesh's space that goes through a place in a view
		Ray RayOf(const Sculpted& sculpted, const ViewState& view, double x, double y)
		{
			return sculpted.In(view.camera.RayAt(x, y, view.height));
		}

		Property Number(const char* name, double value, double least, double most, double slider, std::function<void(double)> set)
		{
			Property property;
			property.kind = Property::Kind::Number;
			property.name = name;
			property.value = value;
			property.min = least;
			property.max = most;
			property.slider = slider;
			property.atRight = true;
			property.decimals = 2;
			property.set = [set = std::move(set)](const Value& to, bool) { set(std::get<double>(to)); };
			return property;
		}

		Property Pen(Editor& editor, bool& on)
		{
			Property property;
			property.kind = Property::Kind::Check;
			property.icon = "pen";
			property.name = "Pressure";
			property.value = on;
			property.set = [&editor, &on](const Value& to, bool) {
				on = std::get<bool>(to);
				editor.Tell(Editor::What::Tools);
			};
			return property;
		}

		Property Buttons(std::vector<Choice> choices, std::string now, std::function<void(const std::string&)> set)
		{
			Property property;
			property.kind = Property::Kind::Buttons;
			property.choices = std::move(choices);
			property.value = std::move(now);
			property.set = [set = std::move(set)](const Value& to, bool) { set(std::get<std::string>(to)); };
			return property;
		}

		PropertyRow Wide(std::vector<Property> fields)
		{
			PropertyRow row;
			row.form = PropertyRow::Form::Wide;
			row.fields = std::move(fields);
			return row;
		}

		constexpr std::pair<Falloff, const char*> Falloffs[] = {{Falloff::Smooth, "Smooth"}, {Falloff::Smoother, "Smoother"}, {Falloff::Sphere, "Sphere"}, {Falloff::Root, "Root"},
			{Falloff::Sharp, "Sharp"}, {Falloff::Linear, "Linear"}, {Falloff::Sharper, "Sharper"}, {Falloff::InverseSquare, "Inverse Square"}, {Falloff::Constant, "Constant"}};

		PropertyPanels Panels(Editor& editor)
		{
			auto& sculpt = editor.sculpt;
			auto& brush = sculpt.Now();
			const auto changed = [&editor] { editor.Tell(Editor::What::Tools); };
			PropertyPanel settings{"Brush Settings", {}, true, nullptr, nullptr};
			settings.rows.push_back(Wide({SculptRadius(editor), Pen(editor, brush.radiusPressure)}));
			settings.rows.push_back(Wide({Buttons({{"view", "View"}, {"scene", "Scene"}}, sculpt.inUnits ? "scene" : "view", [&sculpt, changed](const std::string& to) {
				sculpt.inUnits = to == "scene";
				changed();
			})}));
			settings.rows.push_back(Wide({SculptStrength(editor), Pen(editor, brush.strengthPressure)}));
			settings.rows.push_back(Wide({Buttons({{"add", "Add"}, {"subtract", "Subtract"}}, brush.subtract ? "subtract" : "add", [&brush, changed](const std::string& to) {
				brush.subtract = to == "subtract";
				changed();
			})}));
			if (brush.kind != BrushKind::Smooth && brush.kind != BrushKind::Mask)
			{
				settings.rows.push_back(Wide({Number("Auto-Smooth", brush.autoSmooth, 0.0, 1.0, 1.0, [&brush, changed](double to) {
					brush.autoSmooth = to;
					changed();
				})}));
			}

			PropertyPanel falloff{"Falloff", {}, true, nullptr, nullptr};
			Property curve;
			curve.kind = Property::Kind::Choice;
			for (const auto& [which, name] : Falloffs)
			{
				curve.choices.push_back({name, name});
				if (which == brush.falloff)
					curve.value = std::string(name);
			}
			curve.set = [&brush, changed](const Value& to, bool) {
				for (const auto& [which, name] : Falloffs)
					brush.falloff = name == std::get<std::string>(to) ? which : brush.falloff;
				changed();
			};
			falloff.rows.push_back(Wide({std::move(curve)}));
			Property graph;
			graph.kind = Property::Kind::Graph;
			for (int i = 0; i <= 48; ++i)
				graph.points.push_back(FalloffAt(brush.falloff, brush.falloff == Falloff::Constant ? 1.0 : 1.0 - i / 48.0));
			falloff.rows.push_back(Wide({std::move(graph)}));

			PropertyPanel symmetry{"Symmetry", {}, false, nullptr, nullptr};
			std::vector<Property> axes;
			for (std::size_t axis = 0; axis < 3; ++axis)
			{
				Property each;
				each.kind = Property::Kind::Check;
				each.name = std::string(1, static_cast<char>('X' + axis));
				each.icon = each.name;
				each.value = sculpt.mirror[axis];
				each.set = [&sculpt, axis, changed](const Value& to, bool) {
					sculpt.mirror[axis] = std::get<bool>(to);
					changed();
				};
				axes.push_back(std::move(each));
			}
			symmetry.rows.push_back(Wide(std::move(axes)));

			PropertyPanel subdivide{"Subdivide", {}, true, nullptr, nullptr};
			auto cuts = Number("Number of Cuts", sculpt.cuts, 1.0, 10.0, 0.0, [&sculpt, changed](double to) {
				sculpt.cuts = static_cast<int>(std::lround(to));
				changed();
			});
			cuts.wholeSteps = true;
			cuts.decimals = 0;
			subdivide.rows.push_back(Wide({std::move(cuts)}));
			Property button;
			button.kind = Property::Kind::Button;
			button.name = "Subdivide";
			if (editor.commands.CanRun("sculpt.subdivide"))
				button.set = [&editor](const Value&, bool) { editor.commands.Run("sculpt.subdivide"); };
			subdivide.rows.push_back(Wide({std::move(button)}));
			return {std::move(settings), std::move(falloff), std::move(symmetry), std::move(subdivide)};
		}
	}

	Property SculptRadius(Editor& editor)
	{
		auto& sculpt = editor.sculpt;
		auto radius = Number("Radius", sculpt.Radius(), sculpt.inUnits ? 0.01 : 1.0, sculpt.inUnits ? SculptSettings::MostUnits : SculptSettings::MostPixels, 3.0, [&editor](double to) {
			editor.sculpt.SetRadius(to);
			editor.Tell(Editor::What::Tools);
		});
		radius.decimals = sculpt.inUnits ? 2 : 0;
		return radius;
	}

	Property SculptStrength(Editor& editor)
	{
		return Number("Strength", editor.sculpt.Now().strength, 0.0, 1.0, 1.0, [&editor](double to) {
			editor.sculpt.Now().strength = to;
			editor.Tell(Editor::What::Tools);
		});
	}

	SculptSettings::SculptSettings()
	{
		for (int i = 0; i < BrushKinds; ++i)
			brushes[static_cast<std::size_t>(i)] = Brush::Of(static_cast<BrushKind>(i));
	}

	void SculptSettings::SetRadius(double radius)
	{
		if (inUnits)
			units = std::clamp(radius, 0.01, MostUnits);
		else
			pixels = std::clamp(radius, 1.0, MostPixels);
	}

	std::string SculptSettings::Text() const
	{
		std::string text = NumberText(static_cast<int>(kind)) + " " + (inUnits ? "1" : "0") + " " + NumberText(pixels) + " " + NumberText(units) + " " + NumberText(cuts);
		for (const bool axis : mirror)
			text += axis ? " 1" : " 0";
		for (const auto& brush : brushes)
		{
			text += " " + NumberText(brush.strength) + " " + NumberText(brush.autoSmooth) + " " + NumberText(static_cast<int>(brush.falloff));
			for (const bool flag : {brush.subtract, brush.radiusPressure, brush.strengthPressure, brush.frontFaces})
				text += flag ? " 1" : " 0";
		}
		return text;
	}

	void SculptSettings::Read(const std::string& text)
	{
		std::vector<double> values;
		std::istringstream words(text);
		for (std::string word; words >> word;)
		{
			const auto number = ParseNumber(word);
			if (!number)
				return;
			values.push_back(*number);
		}
		if (values.size() != 8 + brushes.size() * 7)
			return;
		std::size_t at = 0;
		const auto next = [&](double least, double most) { return std::clamp(values[at++], least, most); };
		kind = before = static_cast<BrushKind>(static_cast<int>(next(0.0, BrushKinds - 1.0)));
		inUnits = next(0.0, 1.0) != 0.0;
		pixels = next(1.0, MostPixels);
		units = next(0.01, MostUnits);
		cuts = static_cast<int>(next(1.0, 10.0));
		for (bool& axis : mirror)
			axis = next(0.0, 1.0) != 0.0;
		for (auto& brush : brushes)
		{
			brush.strength = next(0.0, 1.0);
			brush.autoSmooth = next(0.0, 1.0);
			brush.falloff = static_cast<Falloff>(static_cast<int>(next(0.0, std::size(Falloffs) - 1.0)));
			for (bool* flag : {&brush.subtract, &brush.radiusPressure, &brush.strengthPressure, &brush.frontFaces})
				*flag = next(0.0, 1.0) != 0.0;
		}
	}

	const std::array<BrushInfo, BrushKinds>& BrushInfos()
	{
		static constexpr std::array<BrushInfo, BrushKinds> infos{{
			{BrushKind::Draw, "tool.brush_draw", "Draw", "brush_draw", "V"},
			{BrushKind::ClayStrips, "tool.brush_clay_strips", "Clay Strips", "brush_clay_strips", "C"},
			{BrushKind::Inflate, "tool.brush_inflate", "Inflate", "brush_inflate", "I"},
			{BrushKind::Crease, "tool.brush_crease", "Crease", "brush_crease", "Shift C"},
			{BrushKind::Smooth, "tool.brush_smooth", "Smooth", "brush_smooth", "S"},
			{BrushKind::Flatten, "tool.brush_flatten", "Flatten", "brush_flatten", "Shift T"},
			{BrushKind::Grab, "tool.brush_grab", "Grab", "brush_grab", "G"},
			{BrushKind::Mask, "tool.brush_mask", "Mask", "brush_mask", "M"},
		}};
		return infos;
	}

	const BrushInfo& InfoOf(BrushKind kind)
	{
		return BrushInfos()[static_cast<std::size_t>(kind)];
	}

	double Sculpted::RadiusAt(const SculptSettings& settings, const ViewState& view, const Vector3d& place) const
	{
		if (settings.inUnits)
			return settings.units;
		const auto& camera = view.camera;
		return settings.pixels * camera.UnitsPerPixel(view.height) * (camera.orthographic ? 1.0 : std::max(0.01, Dot(place - camera.Position(), camera.Forward())) / camera.distance);
	}

	Vector3d Sculpted::Out(const Vector3d& place) const
	{
		return VectorTransform(place, MatrixOf(placement));
	}

	Vector3d Sculpted::In(const Vector3d& way) const
	{
		return VectorRotate(way, InverseOf(placement));
	}

	Ray Sculpted::In(const Ray& ray) const
	{
		const auto inverse = InverseOf(placement);
		return {VectorTransform(ray.from, inverse), VectorRotate(ray.along, inverse), ray.most};
	}

	Vector3d Sculpted::OutNormal(const Vector3d& normal) const
	{
		const auto& scale = placement.scale;
		return Turned(math::Normalized({normal.x / scale.x, normal.y / scale.y, normal.z / scale.z}));
	}

	Vector3d Sculpted::Turned(const Vector3d& normal) const
	{
		return VectorRotate(normal, MatrixOf({{}, placement.angles, {1.0, 1.0, 1.0}}));
	}

	bool BrushCircle::Always(const Editor& editor) const
	{
		return editor.mode == Mode::Sculpt;
	}

	std::optional<Sculpted> BrushCircle::Open(const Editor& editor) const
	{
		if (editor.mode != Mode::Sculpt)
		{
			mesh_.reset();
			return std::nullopt;
		}
		const auto mesh = editor.EditedMesh();
		if (!mesh)
			return std::nullopt;
		if (!mesh_ || !mesh_->Take(mesh))
			mesh_ = std::make_shared<SculptMesh>(mesh);
		const auto& placement = editor.Shown(editor.Editing())->placement;
		if (!mesh_->SetScale(placement.scale))
			return std::nullopt;
		return Sculpted{mesh_, placement};
	}

	bool BrushCircle::Hover(const Editor& editor, const Pointer& at)
	{
		over_ = editor.mode == Mode::Sculpt ? at.view : nullptr;
		if (!over_)
			mesh_.reset();
		return over_;
	}

	void BrushCircle::Draw(const Editor& editor, const ViewState& view, const MarkColors&, ViewShapes& shapes) const
	{
		if (over_ != &view)
			return;
		const auto sculpted = Open(editor);
		if (!sculpted)
			return;
		const auto& settings = editor.sculpt;
		const auto& at = editor.pointer;
		const auto hit = sculpted->mesh->Cast(RayOf(*sculpted, view, at.x, at.y));
		if (!hit)
		{
			// beside the mesh it's flat in the view
			const double size = settings.inUnits ? settings.units / view.camera.UnitsPerPixel(view.height) : settings.pixels;
			shapes.flat.push_back(Round(at.x, at.y, size, Red(0.7), 1.0f));
			shapes.flat.push_back(Round(at.x, at.y, size * settings.Now().strength, Red(0.3), 1.0f));
			return;
		}
		const auto place = sculpted->Out(hit->point);
		const double radius = sculpted->RadiusAt(settings, view, place);
		const auto up = sculpted->mesh->NormalAt(hit->point, radius * settings.Now().around, sculpted->In(-view.camera.Forward()));
		AddCircle(shapes, view, place, up ? sculpted->Turned(*up) : sculpted->OutNormal(hit->normal), radius, settings.Now().strength);
		// where the mirrored ones are
		for (int which = 1; which < 8; ++which)
		{
			const auto& mirror = settings.mirror;
			if (((which & 1) && !mirror[0]) || ((which & 2) && !mirror[1]) || ((which & 4) && !mirror[2]))
				continue;
			const auto& p = hit->point;
			const auto seen = view.camera.See(sculpted->Out({which & 1 ? -p.x : p.x, which & 2 ? -p.y : p.y, which & 4 ? -p.z : p.z}), view.height);
			if (view.camera.orthographic || seen.depth > 1.0)
				shapes.flat.push_back(Dot_(seen.x, seen.y, 2.5, Red(0.9)));
		}
	}

	OperationPtr BrushCircle::Grab(const Editor& editor, const Pointer& at)
	{
		if (!at.view)
			return nullptr;
		auto sculpted = Open(editor);
		return sculpted ? std::make_unique<StrokeOperation>(std::move(*sculpted), editor.sculpt, at) : nullptr;
	}

	StrokeOperation::StrokeOperation(Sculpted sculpted, const SculptSettings& settings, const Pointer& at)
		: sculpted_(std::move(sculpted)), settings_(settings), brush_(settings.Now()), invert_(at.ctrl), view_(at.view), camera_(at.view->camera), height_(at.view->height), pointer_(at)
	{
		if (!at.shift)
			return;
		// the same size as the brush it's done with
		if (settings.kind == BrushKind::Mask)
			brush_.smoothsMask = true;
		else
		{
			const bool pressure = brush_.radiusPressure;
			brush_ = settings.brushes[static_cast<std::size_t>(BrushKind::Smooth)];
			brush_.radiusPressure = pressure;
			brush_.subtract = invert_ = false;
		}
	}

	std::string StrokeOperation::Name() const
	{
		return InfoOf(brush_.kind).name;
	}

	bool StrokeOperation::Begin(const Editor&, const Pointer& at, bool)
	{
		sculpted_.mesh->Begin();
		dab_.toEye = sculpted_.In(-camera_.Forward());
		dab_.invert = invert_;
		waiting_.push_back({at.x, at.y, at.pressure});
		return true;
	}

	Operation::Step StrokeOperation::On(const Editor&, const OperationInput& input)
	{
		using Kind = OperationInput::Kind;
		using Button = OperationInput::Button;
		switch (input.kind)
		{
		case Kind::Move:
			pointer_ = input.at;
			waiting_.push_back({input.at.x, input.at.y, input.at.pressure});
			return Step::Goes;
		case Kind::Release:
			return input.button == Button::Left ? Step::Done : Step::Same;
		case Kind::Press:
			return input.button == Button::Right ? Step::Cancelled : Step::Same;
		case Kind::Key:
			return input.key.name == "Esc" ? Step::Cancelled : Step::Same;
		default:
			return Step::Same;
		}
	}

	Vector3d StrokeOperation::OnPlane(const Sample& at) const
	{
		const auto ray = camera_.RayAt(at.x, at.y, height_);
		const auto forward = camera_.Forward();
		return ray.At(Dot(start_ - ray.from, forward) / Dot(ray.along, forward));
	}

	void StrokeOperation::Touch(const Sample& at)
	{
		const auto plane = OnPlane(at);
		dab_.moved = sculpted_.In(plane - lastPlane_);
		const auto hit = sculpted_.mesh->Cast(sculpted_.In(camera_.RayAt(at.x, at.y, height_)), !brush_.builds);
		if (!hit)
			return;
		lastPlane_ = plane;
		dab_.at = hit->point;
		dab_.normal = hit->normal;
		dab_.pressure = at.pressure;
		sculpted_.mesh->Do(brush_, dab_, settings_.mirror);
	}

	void StrokeOperation::Follow(const Sample& to)
	{
		if (!started_)
		{
			last_ = to;
			// it waits for the mesh
			const auto hit = sculpted_.mesh->Cast(sculpted_.In(camera_.RayAt(to.x, to.y, height_)), true);
			if (!hit)
				return;
			started_ = true;
			start_ = lastPlane_ = sculpted_.Out(hit->point);
			dab_.at = hit->point;
			dab_.normal = hit->normal;
			ViewState seen;
			seen.camera = camera_;
			seen.height = height_;
			dab_.radius = sculpted_.RadiusAt(settings_, seen, start_);
			pixels_ = settings_.inUnits ? dab_.radius / sculpted_.RadiusAt({}, seen, start_) * SculptSettings().pixels : settings_.pixels;
			if (const auto up = sculpted_.mesh->NormalAt(hit->point, dab_.radius * brush_.around, dab_.toEye))
				startNormal_ = sculpted_.Turned(*up);
			else
				startNormal_ = sculpted_.OutNormal(hit->normal);
			dab_.evenness = brush_.Evenness(1.0);
			if (brush_.kind != BrushKind::Grab)
				Touch(to);
			return;
		}
		if (brush_.kind == BrushKind::Grab)
		{
			last_ = to;
			return;
		}
		for (;;)
		{
			const double x = to.x - last_.x, y = to.y - last_.y, length = std::hypot(x, y);
			const double full = 2.0 * pixels_ * brush_.spacing / 100.0, apart = std::max(1.0, full * brush_.SizeAt(last_.pressure));
			if (length < apart)
				return;
			const double part = apart / length;
			last_ = {last_.x + x * part, last_.y + y * part, last_.pressure + (to.pressure - last_.pressure) * part};
			dab_.evenness = brush_.Evenness(apart / std::max(full, 1e-6));
			Touch(last_);
		}
	}

	void StrokeOperation::Do(Stage& stage, bool last)
	{
		for (const auto& sample : waiting_)
			Follow(sample);
		if (!waiting_.empty() && started_ && brush_.kind == BrushKind::Grab)
		{
			// from where it started, however it got here
			dab_.moved = sculpted_.In(OnPlane(last_) - start_);
			dab_.pressure = last_.pressure;
			sculpted_.mesh->Do(brush_, dab_, settings_.mirror);
		}
		waiting_.clear();
		const auto was = stage.Mesh();
		const auto& mesh = sculpted_.mesh->Mesh();
		// one that came back to where it was isn't an edit
		if (mesh != was && was && !(last && mesh->positions == was->positions && ChangedMask(*was, *mesh).empty()))
			stage.SetMesh(mesh);
	}

	void StrokeOperation::Draw(const Editor&, const ViewState& view, const MarkColors&, ViewShapes& shapes) const
	{
		if (&view != view_)
			return;
		if (brush_.kind == BrushKind::Grab && started_)
			return AddCircle(shapes, view, OnPlane(last_), startNormal_, dab_.radius, brush_.strength);
		const auto hit = sculpted_.mesh->Cast(sculpted_.In(camera_.RayAt(pointer_.x, pointer_.y, height_)));
		if (!hit)
			return;
		const auto place = sculpted_.Out(hit->point);
		const double radius = started_ ? dab_.radius : sculpted_.RadiusAt(settings_, view, place);
		const auto up = sculpted_.mesh->NormalAt(hit->point, radius * brush_.around, dab_.toEye);
		AddCircle(shapes, view, place, up ? sculpted_.Turned(*up) : sculpted_.OutNormal(hit->normal), radius, brush_.strength);
	}

	BrushSizeOperation::BrushSizeOperation(SculptSettings& settings, bool strength) : settings_(settings), strength_(strength), was_(Value()) {}

	BrushSizeOperation::~BrushSizeOperation()
	{
		if (!done_)
			Set(was_);
	}

	void BrushSizeOperation::Set(double value)
	{
		if (strength_)
			settings_.Now().strength = std::clamp(value, 0.0, 1.0);
		else
			settings_.SetRadius(value);
	}

	double BrushSizeOperation::PixelsOf(double value) const
	{
		return strength_ ? StrengthMost - value * (StrengthMost - StrengthLeast) : value / unitsPerPixel_;
	}

	bool BrushSizeOperation::Begin(const Editor& editor, const Pointer& at, bool)
	{
		if (!at.view)
			return false;
		view_ = at.view;
		last_ = at;
		if (settings_.inUnits && !strength_)
		{
			// as big as it is where the mouse is on the mesh
			const auto& camera = view_->camera;
			unitsPerPixel_ = camera.UnitsPerPixel(view_->height);
			const auto& object = editor.Shown(editor.Editing());
			const auto mesh = editor.EditedMesh();
			if (object && mesh && !camera.orthographic)
			{
				const Sculpted sculpted{nullptr, object->placement};
				if (const auto hit = TreeOf(*mesh)->Cast(RayOf(sculpted, *view_, at.x, at.y), {mesh.get(), true}))
					unitsPerPixel_ *= Dot(sculpted.Out(hit->point) - camera.Position(), camera.Forward()) / camera.distance;
			}
		}
		// its edge is where the mouse is
		distance_ = PixelsOf(Value());
		x_ = at.x - distance_;
		y_ = at.y;
		return true;
	}

	Operation::Step BrushSizeOperation::On(const Editor&, const OperationInput& input)
	{
		using Kind = OperationInput::Kind;
		using Button = OperationInput::Button;
		switch (input.kind)
		{
		case Kind::Press:
			return input.button == Button::Right ? Step::Cancelled : input.button == Button::Left ? Step::Done : Step::Pass;
		case Kind::Key:
			if (input.key.name == "Esc")
				return Step::Cancelled;
			if (input.key.name == "Enter" || input.key.name == "Numpad Enter")
				return Step::Done;
			if (!typed_.Take(input.key))
				return Step::Same;
			break;
		case Kind::Move:
			distance_ += (std::hypot(input.at.x - x_, input.at.y - y_) - std::hypot(last_.x - x_, last_.y - y_)) * (input.at.shift ? 0.1 : 1.0);
			last_ = input.at;
			break;
		default:
			return Step::Same;
		}
		if (const auto typed = typed_[0])
			Set(*typed);
		else
		{
			double value = strength_ ? (StrengthMost - distance_) / (StrengthMost - StrengthLeast) : distance_ * unitsPerPixel_;
			if (input.at.ctrl)
			{
				const double by = strength_ ? 0.1 : 5.0;
				value = std::round(value / by) * by;
			}
			Set(value);
		}
		return Step::Goes;
	}

	std::string BrushSizeOperation::Status(const Editor&) const
	{
		const auto typed = typed_.Text(0);
		return Name() + ": " + (typed.empty() ? NumberText(Value(), strength_ || settings_.inUnits ? 2 : 0) : typed);
	}

	void BrushSizeOperation::Draw(const Editor&, const ViewState& view, const MarkColors&, ViewShapes& shapes) const
	{
		if (&view != view_)
			return;
		auto disc = Round(x_, y_, PixelsOf(Value()), Red(0.9), 2.0f);
		disc.fill = Red(0.15);
		shapes.flat.push_back(std::move(disc));
		shapes.flat.push_back(Round(x_, y_, strength_ ? StrengthMost : PixelsOf(was_), Red(0.45), 1.0f));
		shapes.texts.push_back({x_, y_, NumberText(Value(), strength_ || settings_.inUnits ? 2 : 0), true});
	}

	void AddSculpting(Editor& editor)
	{
		constexpr auto* place = "Sculpt";
		const auto sculpting = [&editor] { return editor.mode == Mode::Sculpt; };
		const auto pick = [&editor](BrushKind kind) {
			auto& sculpt = editor.sculpt;
			// again for the one before
			if (kind == BrushKind::Mask && sculpt.kind == kind && editor.tool == InfoOf(kind).id)
				kind = sculpt.before;
			if (sculpt.kind != kind)
				sculpt.before = sculpt.kind;
			sculpt.kind = kind;
			editor.tool = InfoOf(kind).id;
			editor.Tell(Editor::What::Tools);
			editor.Tell(Editor::What::View);
		};
		for (const auto& each : BrushInfos())
		{
			editor.commands.Add({each.id, each.name, place, ParseKeys(each.keys), each.icon, [pick, kind = each.kind] { pick(kind); }, sculpting, [&editor, id = each.id] { return editor.tool == id; }});
			editor.toolPanels[each.id] = [&editor] { return Panels(editor); };
		}
		editor.commands.Add({"mode.sculpt", "Sculpt Mode", "3D View", {}, "sculpt", [&editor] { editor.SetMode(Mode::Sculpt); },
			[&editor] { return editor.Active() && std::holds_alternative<MeshPtr>(editor.Active()->shape); }, sculpting});
		editor.commands.Add({"mode.menu", "Mode", "3D View", ParseKeys("Ctrl Tab"), {}, [&editor] { editor.window.popup(ModeMenu()); }, [&editor] { return editor.window.popup != nullptr; }});
		// its own Tab, the other one is Object Mode's
		editor.commands.Add({"sculpt.edit_mode", "Edit Mode", place, ParseKeys("Tab"), "mesh", [&editor] { editor.SetMode(Mode::Edit); }, sculpting});
		const auto size = [&editor](bool strength) { return [&editor, strength] { editor.Start(std::make_unique<BrushSizeOperation>(editor.sculpt, strength)); }; };
		const auto inView = [&editor] { return editor.mode == Mode::Sculpt && editor.view && editor.pointer.view; };
		editor.commands.Add({"sculpt.radius", "Radius", place, ParseKeys("F"), {}, size(false), inView});
		editor.commands.Add({"sculpt.strength", "Strength", place, ParseKeys("Shift F"), {}, size(true), inView});
		const auto scale = [&editor](double by) {
			return [&editor, by] {
				auto& sculpt = editor.sculpt;
				const double to = sculpt.Radius() * by;
				sculpt.SetRadius(sculpt.inUnits ? to : by > 1.0 ? std::ceil(to) : std::floor(to));
				editor.Tell(Editor::What::Tools);
				editor.Tell(Editor::What::View);
			};
		};
		editor.commands.Add({"sculpt.smaller", "Smaller Brush", place, ParseKeys("["), {}, scale(0.9), sculpting, nullptr, true});
		editor.commands.Add({"sculpt.bigger", "Bigger Brush", place, ParseKeys("]"), {}, scale(1.0 / 0.9), sculpting, nullptr, true});

		const auto flag = [&](const char* id, const char* text, const char* icon, std::function<bool&()> which) {
			editor.commands.Add({id, text, place, {}, icon, [&editor, which] {
				which() = !which();
				editor.Tell(Editor::What::Tools);
			}, sculpting, [which] { return which(); }});
		};
		flag("sculpt.mirror_x", "Mirror X", "", [&editor]() -> bool& { return editor.sculpt.mirror[0]; });
		flag("sculpt.mirror_y", "Mirror Y", "", [&editor]() -> bool& { return editor.sculpt.mirror[1]; });
		flag("sculpt.mirror_z", "Mirror Z", "", [&editor]() -> bool& { return editor.sculpt.mirror[2]; });
		flag("sculpt.front_faces", "Front Faces Only", "", [&editor]() -> bool& { return editor.sculpt.Now().frontFaces; });
		for (const bool subtract : {false, true})
		{
			editor.commands.Add({subtract ? "sculpt.subtract" : "sculpt.add", subtract ? "Subtract" : "Add", place, {}, subtract ? "minus" : "plus", [&editor, subtract] {
				editor.sculpt.Now().subtract = subtract;
				editor.Tell(Editor::What::Tools);
			}, sculpting, [&editor, subtract] { return editor.sculpt.Now().subtract == subtract; }});
		}

		const auto change = [&editor](const char* name, const std::function<MeshPtr(const MeshPtr&)>& fn) {
			const auto mesh = editor.EditedMesh();
			auto made = mesh ? fn(mesh) : nullptr;
			if (made)
				editor.ChangeObject(name, false, editor.Editing(), [&](Object& object) { object.shape = std::move(made); });
			editor.Tell(Editor::What::View);
		};
		editor.commands.Add({"sculpt.mask_clear", "Clear Mask", place, ParseKeys("Alt M"), {}, [change] { change("Clear Mask", WithoutMask); }, sculpting});
		editor.commands.Add({"sculpt.mask_invert", "Invert Mask", place, ParseKeys("Ctrl I"), {}, [change] { change("Invert Mask", WithMaskInverted); }, sculpting});
		editor.commands.Add({"sculpt.subdivide", "Subdivide", place, {}, {}, [&editor, change] {
			change("Subdivide", [&editor](const MeshPtr& mesh) { return SubdivideAll(*mesh, editor.sculpt.cuts); });
		}, [&editor, sculpting] {
			const auto mesh = sculpting() ? editor.EditedMesh() : nullptr;
			const auto parts = static_cast<std::size_t>(editor.sculpt.cuts) + 1;
			return mesh && !mesh->Empty() && mesh->CornerCount() * parts * parts <= MostCorners;
		}});
		editor.handles.push_back(std::make_unique<BrushCircle>());
	}
}
