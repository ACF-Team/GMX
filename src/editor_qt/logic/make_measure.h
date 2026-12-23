#pragma once

#include "editor_qt/logic/make_view.h"
#include "editor_qt/logic/operation.h"

#include <optional>

namespace gmx::editor
{
	/// A line between two places with how long it is
	class MeasureTool : public Handles
	{
	public:
		static constexpr const char* Name = "tool.measure";

		explicit MeasureTool(Editor& editor);

		void Draw(const Editor& editor, const ViewState& view, const MarkColors& colors, ViewShapes& shapes) const override;
		bool Hover(const Editor& editor, const Pointer& at) override;
		OperationPtr Grab(const Editor& editor, const Pointer& at) override;
		OperationPtr Drag(const Pointer& at);

		struct Line
		{
			math::Vector3d from;
			math::Vector3d to;
		};
		const std::optional<Line>& Measured() const { return line_; }
		void PutAway();

	private:
		OperationPtr Pull(math::Vector3d Line::*end, std::optional<Line> was);
		math::Vector3d Line::*EndAt(const Pointer& at) const;

		Editor& editor_;
		std::optional<Line> line_;
		math::Vector3d Line::*hot_ = nullptr;
	};
}
