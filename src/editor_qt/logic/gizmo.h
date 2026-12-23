#pragma once

#include "editor_qt/logic/transform_frame.h"
#include "editor_qt/logic/view_picture.h"

#include <memory>
#include <optional>
#include <vector>

namespace gmx::editor
{
	/// Arrows, rings and boxes at what's selected, for the Move, Rotate and Scale tools. The same size however far away
	class Gizmo final : public Handles
	{
	public:
		/// What it starts goes by these
		explicit Gizmo(Proportional& near) : near_(near) {}

		void Draw(const Editor& editor, const ViewState& view, const MarkColors& colors, ViewShapes& shapes) const override;
		bool Hover(const Editor& editor, const Pointer& at) override;
		OperationPtr Grab(const Editor& editor, const Pointer& at) override;

	private:
		struct Handle
		{
			enum class Kind
			{
				/// Along an axis, or across one
				Arrow,
				Box,
				Plane,
				/// Around an axis
				Ring,
				/// In the view
				Circle,
			};
			Kind kind = Kind::Arrow;
			int axis = 0;

			bool operator==(const Handle&) const = default;
		};
		struct Placed
		{
			Handle handle;
			/// In the view, from the middle of it
			std::vector<FlatLine::Point> points;
			/// Past the pivot
			double depth = 0.0;
			/// Less when it's nearly edge on
			double shows = 1.0;
		};

		/// The far ones first
		std::vector<Placed> Place(const Editor& editor, const ViewState& view) const;
		std::optional<Handle> At(const Editor& editor, const Pointer& at) const;

		Proportional& near_;
		KeptFrame frame_;
		std::optional<Handle> hot_;
		/// The view that's over, compared only
		const ViewState* hotIn_ = nullptr;
	};

	/// Red and white, with a cross, wherever it is
	void DrawCursor(const Editor& editor, const ViewState& view, ViewShapes& shapes);
	/// Puts the 3D cursor on what's under the mouse, or as deep as it is when nothing's there
	void PlaceCursor(Editor& editor, const Pointer& at);
}
