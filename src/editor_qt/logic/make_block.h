#pragma once

#include "editor_qt/logic/make_shapes.h"
#include "editor_qt/logic/operation.h"
#include "editor_qt/logic/view_picture.h"

#include <array>
#include <optional>
#include <string>
#include <vector>

namespace gmx::editor
{
	/// A shape's own rows, in the order they're shown
	std::vector<Property> SettingsOf(ShapeKind kind, const ShapeSettings& settings, std::function<void(const ShapeSettings&, bool again)> set);

	/// Adds a shape: an object, or in Edit Mode part of the mesh
	class AddShapeOperation : public Operation
	{
	public:
		AddShapeOperation(ShapeKind kind, const Box& box, const ShapeSettings& settings, std::string material)
			: kind_(kind), box_(box), settings_(settings), material_(std::move(material)), id_(Id::New())
		{
		}

		std::string Name() const override { return std::string("Add ") + NameOf(kind_); }
		void Do(Stage& stage, bool last) override;
		std::vector<PropertyRow> Settings(const Editor& editor, Changed changed) override;

	private:
		ShapeKind kind_;
		Box box_;
		ShapeSettings settings_;
		std::string material_;
		Id id_;
	};

	/// A shape where the middle of the current view is, standing on what's there. Null without a view
	OperationPtr AddShapeAt(const Editor& editor, ShapeKind kind);

	/// Hammer's Block Tool: a box that's drawn, sized and moved in any view, and becomes a shape with Enter
	class BlockTool : public Handles
	{
	public:
		static constexpr const char* Name = "tool.block";

		explicit BlockTool(Editor& editor);

		void Draw(const Editor& editor, const ViewState& view, const MarkColors& colors, ViewShapes& shapes) const override;
		bool Hover(const Editor& editor, const Pointer& at) override;
		OperationPtr Grab(const Editor& editor, const Pointer& at) override;
		/// A new box, or null when there can't be one there
		OperationPtr Start(const Editor& editor, const Pointer& at);

		bool Has() const { return box_.has_value(); }
		const std::optional<Box>& Drawn() const { return box_; }
		/// The shape in the box, and the box is gone
		void Make();
		void PutAway();
		PropertyPanels Panels();

		ShapeKind Kind() const { return kind_; }
		void SetKind(ShapeKind kind);
		ShapeSettings Now() const;

	private:
		class Drag;

		/// How the box was drawn, for the shape to stand the right way
		struct HowDrawn
		{
			/// Into the view, or out of the surface
			std::size_t through = 2;
			/// The narrower side along the ground
			std::size_t narrow = 1;
			bool side = false;
			/// Drawn from high to low along each axis
			std::array<bool, 3> back{};
			/// Hangs from it
			bool down = false;
		};
		struct Handle
		{
			/// Which sides of the box it moves: 1 the high one, -1 the low one
			std::array<int, 3> sides{};
			FlatLine::Point at;
			/// On the far side
			bool behind = false;
		};
		/// The ones in front last
		std::vector<Handle> HandlesIn(const ViewState& view) const;
		std::optional<std::array<int, 3>> At(const Pointer& at) const;
		void Show();

		Editor& editor_;
		std::optional<Box> box_;
		/// The last one there was
		Box last_{{0.0, 0.0, 0.0}, {64.0, 64.0, 64.0}};
		HowDrawn drawn_;
		ShapeKind kind_ = ShapeKind::Box;
		std::array<ShapeSettings, ShapeKinds> settings_;
		std::optional<std::array<int, 3>> hot_;
		/// The shape, for its lines
		struct Preview
		{
			ShapeKind kind = ShapeKind::Box;
			Box box;
			ShapeSettings settings;
			hammermesh::MeshData mesh;
		};
		mutable std::optional<Preview> preview_;
	};
}
