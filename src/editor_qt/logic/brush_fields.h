#pragma once

#include "editor/sculpt.h"
#include "editor_qt/logic/operation.h"
#include "editor_qt/logic/typed_numbers.h"
#include "editor_qt/logic/view_shapes.h"

#include <functional>
#include <string>
#include <vector>

/// What brushes on meshes and on heightmaps have the same
namespace gmx::editor
{
	/// Blender's red, by how much it shows
	constexpr ShapeColor BrushRed(double alpha)
	{
		return static_cast<ShapeColor>(alpha * 255.0) << 24 | 0xff6363;
	}
	/// A circle in a view
	FlatLine BrushRound(double x, double y, double radius, ShapeColor color, float width);

	/// With Property::slider
	Property BrushNumber(const char* name, double value, double least, double most, double slider, std::function<void(double)> set);
	/// Whether a pen's pressure counts
	Property BrushPen(Editor& editor, bool& on);
	Property BrushButtons(std::vector<Choice> choices, std::string now, std::function<void(const std::string&)> set);
	PropertyRow BrushRow(std::vector<Property> fields);
	PropertyPanel FalloffPanel(Falloff& falloff, std::function<void()> changed);

	/// A radius or strength as F and Shift F turn it
	struct BrushDial
	{
		std::function<double()> value;
		std::function<void(double)> set;
		/// For a radius in the world: what a pixel is under the mouse. Null for one in pixels
		std::function<double(const Editor& editor, const Pointer& at)> unitsPerPixel;
	};

	/// The radius or strength from how far the mouse is from the circle's middle
	class BrushSizeOperation : public Operation
	{
	public:
		BrushSizeOperation(BrushDial dial, bool strength);
		~BrushSizeOperation() override;

		std::string Name() const override { return strength_ ? "Strength" : "Radius"; }
		void Do(Stage&, bool last) override { done_ = done_ || last; }
		bool Begin(const Editor& editor, const Pointer& at, bool drag) override;
		Step On(const Editor& editor, const OperationInput& input) override;
		std::string Status(const Editor& editor) const override;
		void Draw(const Editor& editor, const ViewState& view, const MarkColors& colors, ViewShapes& shapes) const override;

	private:
		double PixelsOf(double value) const;

		const BrushDial dial_;
		bool strength_;
		double was_;
		bool done_ = false;
		const ViewState* view_ = nullptr;
		double x_ = 0.0, y_ = 0.0;
		/// Slower with Shift, so not always where the mouse is
		double distance_ = 0.0;
		Pointer last_;
		double unitsPerPixel_ = 1.0;
		TypedNumbers typed_{1};
	};
}
