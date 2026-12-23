#include "editor_qt/logic/make_measure.h"

#include "editor_qt/logic/numbers.h"

#include <algorithm>
#include <cmath>

namespace gmx::editor
{
	using math::Vector3d;

	MeasureTool::MeasureTool(Editor& editor) : editor_(editor)
	{
		editor.Watch([this](Editor::What what) {
			if (what == Editor::What::Map || (what == Editor::What::Tools && editor_.tool != Name))
				line_.reset();
		});
	}

	Vector3d MeasureTool::Line::*MeasureTool::EndAt(const Pointer& at) const
	{
		if (!line_ || !at.view)
			return nullptr;
		ViewShapes none;
		const Sketch sketch(*at.view, none);
		for (const auto end : {&Line::to, &Line::from})
		{
			if (const auto place = sketch.At((*line_).*end); place && Sketch::Over(at, *place))
				return end;
		}
		return nullptr;
	}

	OperationPtr MeasureTool::Pull(Vector3d Line::*end, std::optional<Line> was)
	{
		return std::make_unique<ToolDrag>(ToolDrag::Does{"Measure",
			[this, end](const Pointer& to) { (*line_).*end = SpotAt(editor_, to, (*line_).*end).point; },
			[this, was] { line_ = was; },
			[this] {
				const auto by = line_ ? line_->to - line_->from : Vector3d();
				return "DX: " + NumberText(by.x, 3) + "   DY: " + NumberText(by.y, 3) + "   DZ: " + NumberText(by.z, 3) + "   (" + NumberText(Length(by), 3) + ")";
			},
			this});
	}

	OperationPtr MeasureTool::Drag(const Pointer& at)
	{
		const auto was = line_;
		auto depth = at.view->camera.target;
		if (const auto hit = SurfaceAt(editor_, at); hit.object)
			depth = hit.point;
		const auto from = SpotAt(editor_, at, depth).point;
		line_ = Line{from, from};
		return Pull(&Line::to, was);
	}

	OperationPtr MeasureTool::Grab(const Editor& editor, const Pointer& at)
	{
		const auto end = editor.tool == Name ? EndAt(at) : nullptr;
		return end ? Pull(end, line_) : nullptr;
	}

	bool MeasureTool::Hover(const Editor& editor, const Pointer& at)
	{
		hot_ = editor.tool == Name ? EndAt(at) : nullptr;
		return hot_ != nullptr;
	}

	void MeasureTool::PutAway()
	{
		line_.reset();
		editor_.Tell(Editor::What::Tools);
		editor_.Tell(Editor::What::View);
	}

	void MeasureTool::Draw(const Editor& editor, const ViewState& view, const MarkColors& colors, ViewShapes& shapes) const
	{
		if (!line_ || editor.tool != Name)
			return;
		Sketch sketch(view, shapes);
		sketch.Line(line_->from, line_->to, colors.selected, 2.0f);
		for (const auto end : {&Line::from, &Line::to})
		{
			if (const auto at = sketch.At((*line_).*end))
				sketch.Square(*at, colors.selected, hot_ == end ? colors.selected : HandleFill);
		}
		const auto a = sketch.At(line_->from), b = sketch.At(line_->to);
		if (!a || !b || line_->from == line_->to)
			return;
		// beside the line, over it
		double x = b->y - a->y, y = a->x - b->x;
		const double length = std::max(std::hypot(x, y), 1.0);
		if (y > 0.0)
			x = -x, y = -y;
		sketch.Tag(Sketch::Point{(a->x + b->x) / 2.0 + x / length * 24.0, (a->y + b->y) / 2.0 + y / length * 18.0}, NumberText(Length(line_->to - line_->from), 3));
	}
}
