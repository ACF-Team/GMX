#pragma once

#include "editor/document.h"
#include "editor/mesh_parts.h"
#include "editor_qt/logic/camera.h"
#include "editor_qt/logic/keys.h"
#include "editor_qt/logic/properties.h"
#include "editor_qt/logic/selection.h"

#include "gmx/math/matrix.h"

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace gmx::editor
{
	class Editor;
	struct MarkColors;
	struct ViewShapes;
	struct ViewState;

	/// Where the mouse is over a view, in pixels from its middle, right and down positive. It goes on past the view's edges
	/// while an operation runs
	struct Pointer
	{
		const ViewState* view = nullptr;
		double x = 0.0;
		double y = 0.0;
		bool ctrl = false;
		bool shift = false;
		bool alt = false;
		/// A pen's, 1 for a mouse
		double pressure = 1.0;
		/// The second press of a double click
		bool twice = false;
	};

	struct OperationInput
	{
		enum class Kind
		{
			Move,
			Press,
			Release,
			Key,
			KeyUp,
			Wheel,
		};
		enum class Button
		{
			None,
			Left,
			Right,
			Middle,
		};

		Kind kind = Kind::Move;
		Pointer at;
		Button button = Button::None;
		Key key;
		/// Up is positive
		double notches = 0.0;
	};

	/// What an operation makes of the map, each time from the map as it was before it
	class Stage
	{
	public:
		Stage(const Editor& editor, Document::Draft& draft, const Selection& before, MeshPartsPtr partsBefore, Id editing)
			: editor(editor), draft(draft), before(before), partsBefore(std::move(partsBefore)), editing(editing)
		{
		}

		const Editor& editor;
		Document::Draft& draft;
		/// What was selected when it started
		const Selection& before;
		/// Null outside Edit Mode
		const MeshPartsPtr partsBefore;
		/// The mesh in Edit Mode
		const Id editing;

		/// The mesh in Edit Mode as it is on the stage. Null for none
		MeshPtr Mesh() const;
		/// With what's selected in it after. Null keeps that when the mesh has as many parts, else nothing is
		void SetMesh(MeshPtr mesh, MeshPartsPtr parts = nullptr);
		/// What SetMesh had selected. Null for nothing
		const MeshPartsPtr& PartsAfter() const { return parts_; }
		/// Shown at once
		void SetSelection(Selection selection) { selection_ = std::move(selection); }
		void SetParts(MeshPartsPtr parts) { parts_ = std::move(parts); }
		/// All that's selected moved as one, while it's dragged: much faster than changing each. In Edit Mode it's the whole
		/// mesh. Only shown, so never on the last time
		void Carry(const math::Matrix3x4d& by) { carry_ = by; }

	private:
		friend class Editor;

		std::optional<Selection> selection_;
		MeshPartsPtr parts_;
		std::optional<math::Matrix3x4d> carry_;
	};

	/// Something done to the map that can take its settings from the mouse and keys while it's shown, and have them
	/// changed after. Editor::Start runs one
	class Operation
	{
	public:
		enum class Step
		{
			/// Shown again with its settings as they are
			Goes,
			/// Nothing changed
			Same,
			Done,
			Cancelled,
			/// Not for it: the view's own controls get it
			Pass,
		};

		virtual ~Operation() = default;

		/// As undo and the box with its settings call it
		virtual std::string Name() const = 0;
		/// All of it. last is false while it's only shown
		virtual void Do(Stage& stage, bool last) = 0;
		/// Once, before anything else. False for one that's done at once. drag: the mouse button is held and lets go to finish
		virtual bool Begin(const Editor&, const Pointer&, bool drag) { return drag; }
		virtual Step On(const Editor&, const OperationInput&) { return Step::Same; }
		/// Whether the mouse comes back in at a view's other side, for what can go on and on
		virtual bool Wraps() const { return true; }
		/// In the view's header while it runs
		virtual std::string Status(const Editor&) const { return {}; }
		/// What the mouse and keys do, at the bottom of the window
		struct Hint
		{
			/// An icon's name, or keys with spaces between them
			std::string icon;
			std::string keys;
			std::string text;
		};
		virtual std::vector<Hint> Hints() const { return {{"mouse_left", {}, "Confirm"}, {"mouse_right", {}, "Cancel"}}; }
		/// Over the view. The view may not be the one it runs in
		virtual void Draw(const Editor&, const ViewState&, const MarkColors&, ViewShapes&) const {}

		/// changed( again ) does it again with them. again is true while the same drag goes on
		using Changed = std::function<void(bool again)>;
		virtual std::vector<PropertyRow> Settings(const Editor&, Changed) { return {}; }
	};
	using OperationPtr = std::unique_ptr<Operation>;

	/// Shapes over the views that can be taken hold of, as a gizmo's arrows
	class Handles
	{
	public:
		virtual ~Handles() = default;
		virtual void Draw(const Editor& editor, const ViewState& view, const MarkColors& colors, ViewShapes& shapes) const = 0;
		/// Whether the mouse is over one. It may look different then
		virtual bool Hover(const Editor& editor, const Pointer& at) = 0;
		/// What dragging the one under the mouse does. Null for nothing there
		virtual OperationPtr Grab(const Editor& editor, const Pointer& at) = 0;
		/// The mouse went out of the view
		virtual void Leave() {}
		/// Whether it's there with the overlays off too
		virtual bool Always(const Editor&) const { return false; }
	};
}
