#include "editor_qt/logic/brush_fields.h"

#include "editor_qt/logic/editor.h"
#include "editor_qt/logic/numbers.h"
#include "editor_qt/logic/view_picture.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace gmx::editor
{
	namespace
	{
		/// Of the circles that show the strength, in pixels: the outer one, and the inner one when it's 1
		constexpr double StrengthMost = 200.0, StrengthLeast = 35.0;

		constexpr std::pair<Falloff, const char*> Falloffs[] = {{Falloff::Smooth, "Smooth"}, {Falloff::Smoother, "Smoother"}, {Falloff::Sphere, "Sphere"}, {Falloff::Root, "Root"},
			{Falloff::Sharp, "Sharp"}, {Falloff::Linear, "Linear"}, {Falloff::Sharper, "Sharper"}, {Falloff::InverseSquare, "Inverse Square"}, {Falloff::Constant, "Constant"}};
	}

	FlatLine BrushRound(double x, double y, double radius, ShapeColor color, float width)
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

	Property BrushNumber(const char* name, double value, double least, double most, double slider, std::function<void(double)> set)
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

	Property BrushPen(Editor& editor, bool& on)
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

	Property BrushButtons(std::vector<Choice> choices, std::string now, std::function<void(const std::string&)> set)
	{
		Property property;
		property.kind = Property::Kind::Buttons;
		property.choices = std::move(choices);
		property.value = std::move(now);
		property.set = [set = std::move(set)](const Value& to, bool) { set(std::get<std::string>(to)); };
		return property;
	}

	PropertyRow BrushRow(std::vector<Property> fields)
	{
		PropertyRow row;
		row.form = PropertyRow::Form::Wide;
		row.fields = std::move(fields);
		return row;
	}

	PropertyPanel FalloffPanel(Falloff& falloff, std::function<void()> changed)
	{
		PropertyPanel panel{"Falloff", {}, true, nullptr, nullptr};
		Property curve;
		curve.kind = Property::Kind::Choice;
		for (const auto& [which, name] : Falloffs)
		{
			curve.choices.push_back({name, name});
			if (which == falloff)
				curve.value = std::string(name);
		}
		curve.set = [&falloff, changed = std::move(changed)](const Value& to, bool) {
			for (const auto& [which, name] : Falloffs)
				falloff = name == std::get<std::string>(to) ? which : falloff;
			changed();
		};
		panel.rows.push_back(BrushRow({std::move(curve)}));
		Property graph;
		graph.kind = Property::Kind::Graph;
		for (int i = 0; i <= 48; ++i)
			graph.points.push_back(FalloffAt(falloff, falloff == Falloff::Constant ? 1.0 : 1.0 - i / 48.0));
		panel.rows.push_back(BrushRow({std::move(graph)}));
		return panel;
	}

	BrushSizeOperation::BrushSizeOperation(BrushDial dial, bool strength) : dial_(std::move(dial)), strength_(strength), was_(dial_.value()) {}

	BrushSizeOperation::~BrushSizeOperation()
	{
		if (!done_)
			dial_.set(was_);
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
		if (dial_.unitsPerPixel)
			unitsPerPixel_ = dial_.unitsPerPixel(editor, at);
		// its edge is where the mouse is
		distance_ = PixelsOf(dial_.value());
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
			dial_.set(*typed);
		else
		{
			double value = strength_ ? (StrengthMost - distance_) / (StrengthMost - StrengthLeast) : distance_ * unitsPerPixel_;
			if (input.at.ctrl)
			{
				const double by = strength_ ? 0.1 : 5.0;
				value = std::round(value / by) * by;
			}
			dial_.set(value);
		}
		return Step::Goes;
	}

	std::string BrushSizeOperation::Status(const Editor&) const
	{
		const auto typed = typed_.Text(0);
		return Name() + ": " + (typed.empty() ? NumberText(dial_.value(), strength_ || dial_.unitsPerPixel ? 2 : 0) : typed);
	}

	void BrushSizeOperation::Draw(const Editor&, const ViewState& view, const MarkColors&, ViewShapes& shapes) const
	{
		if (&view != view_)
			return;
		auto disc = BrushRound(x_, y_, PixelsOf(dial_.value()), BrushRed(0.9), 2.0f);
		disc.fill = BrushRed(0.15);
		shapes.flat.push_back(std::move(disc));
		shapes.flat.push_back(BrushRound(x_, y_, strength_ ? StrengthMost : PixelsOf(was_), BrushRed(0.45), 1.0f));
		shapes.texts.push_back({x_, y_, NumberText(dial_.value(), strength_ || dial_.unitsPerPixel ? 2 : 0), true});
	}
}
