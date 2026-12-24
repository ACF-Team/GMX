#pragma once

#include "editor/pick.h"
#include "editor_qt/logic/view_picture.h"

#include <array>
#include <optional>
#include <span>
#include <string>
#include <vector>

/// What the tools that make things share: where the mouse is in the map, and drawing over a view
namespace gmx::editor
{

	/// Whether places go onto the grid. Ctrl turns it round
	bool Snaps(const Editor& editor, const Pointer& at);
	double Snapped(double value, double grid);
	/// The axis a direction is nearest to
	std::size_t MainAxis(const math::Vector3d& along);

	/// The map's axes in an orthographic view from a side
	struct SideAxes
	{
		std::size_t across = 0;
		std::size_t up = 0;
		std::size_t through = 0;
	};
	/// None for any other view
	std::optional<SideAxes> SideAxesOf(const Camera& camera);

	/// The surface that's seen under the mouse. only: of one object. Null object for none
	Picked SurfaceAt(const Editor& editor, const Pointer& at, Id only = {});

	/// Somewhere to put something
	struct Spot
	{
		math::Vector3d point;
		/// Out of the surface, or up
		math::Vector3d normal{0.0, 0.0, 1.0};
	};
	/// On the surface under the mouse, or the ground, and on the grid along it. In a view from a side only across and up
	/// are the mouse's, and the rest is depth's
	Spot SpotAt(const Editor& editor, const Pointer& at, const math::Vector3d& depth = {});
	/// Where the Add menu puts things: at the 3D cursor when it was put somewhere in view, else what's in its middle
	Spot SpotToAdd(const Editor& editor);
	/// A place on a surface moved along it onto the grid
	math::Vector3d SnappedOn(const math::Vector3d& point, const math::Vector3d& normal, double grid);
	/// Where the mouse is on a plane. None when it's beside it or too far
	std::optional<math::Vector3d> OnPlane(const Pointer& at, const math::Vector3d& point, const math::Vector3d& normal);
	/// How far the mouse has gone along an axis since from, as it's seen at a point
	double AlongAxis(const Pointer& from, const Pointer& to, const math::Vector3d& point, const math::Vector3d& axis);

	/// "200 x 32 x 192"
	std::string SizeText(const math::Vector3d& size);

	/// Draws over a view, in the map's places
	class Sketch
	{
	public:
		using Point = FlatLine::Point;

		Sketch(const ViewState& view, ViewShapes& shapes) : view_(view), shapes_(shapes) {}

		/// None for a place behind the eye
		std::optional<Point> At(const math::Vector3d& point) const;
		void Line(const math::Vector3d& from, const math::Vector3d& to, ShapeColor color, float width = 1.0f, bool dashed = false);
		void Line(Point from, Point to, ShapeColor color, float width = 1.0f, bool dashed = false);
		/// Flat and filled
		void Fill(std::span<const math::Vector3d> corners, ShapeColor color);
		/// A handle
		void Square(const Point& at, ShapeColor line, ShapeColor fill);
		/// A label in a dark box
		void Tag(const Point& at, std::string text);
		void Tag(const math::Vector3d& at, std::string text);

		static constexpr double HandleSize = 7.0;
		/// Whether the mouse is on a handle
		static bool Over(const Pointer& mouse, const Point& at);

	private:
		const ViewState& view_;
		ViewShapes& shapes_;
	};

	/// A drag that changes only what a tool shows. Put back when it's cancelled
	class ToolDrag : public Operation
	{
	public:
		struct Does
		{
			std::string name;
			std::function<void(const Pointer& at)> move;
			std::function<void()> cancel;
			std::function<std::string()> status;
			const Handles* shown = nullptr;
		};

		explicit ToolDrag(Does does) : does_(std::move(does)) {}
		~ToolDrag() override;

		std::string Name() const override { return does_.name; }
		void Do(Stage&, bool last) override { done_ = done_ || last; }
		bool Begin(const Editor& editor, const Pointer& at, bool drag) override;
		Step On(const Editor& editor, const OperationInput& input) override;
		std::string Status(const Editor&) const override { return does_.status ? does_.status() : std::string(); }
		void Draw(const Editor& editor, const ViewState& view, const MarkColors& colors, ViewShapes& shapes) const override;

	private:
		Does does_;
		bool done_ = false;
	};
	/// What a drag's input does: goes on with the mouse until the button lets go
	Operation::Step DragStep(const OperationInput& input);

	inline ShapeColor WithAlpha(ShapeColor color, unsigned alpha) { return (color & 0xffffffu) | alpha << 24; }
	inline constexpr ShapeColor HandleFill = 0xffffffff;

	Property NumberSetting(std::string name, double value, double step, double low, double high, std::function<void(double, bool)> set);
	/// Three numbers under each other
	PropertyRow VectorSetting(std::string label, const math::Vector3d& value, double step, bool wholeSteps, double low, std::function<void(const math::Vector3d&, bool)> set);
	Property ChoiceSetting(std::vector<Choice> choices, std::string value, std::function<void(const std::string&)> set);
	/// One whose class can be typed in as well
	Property ClassSetting(std::vector<Choice> choices, std::string value, std::function<void(const std::string&)> set);
	PropertyRow SettingRow(std::string label, Property property);
}
