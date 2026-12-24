#pragma once

#include "editor_qt/logic/make_view.h"
#include "editor_qt/logic/operation.h"

#include <optional>
#include <string>

namespace gmx::editor
{
	/// Puts a new entity on a surface, where the mouse is while it's held
	class PlaceEntityOperation : public Operation
	{
	public:
		explicit PlaceEntityOperation(std::string classname) : class_(std::move(classname)), id_(Id::New()) {}
		/// Right there, or standing on the surface there
		PlaceEntityOperation(std::string classname, const Spot& spot, bool stands) : class_(std::move(classname)), id_(Id::New()), spot_(spot), stands_(stands), placed_(true) {}

		/// With a key of its own, and as big as that around its origin
		void Give(std::string key, std::string value, const Box& size);

		std::string Name() const override { return "Add Entity"; }
		void Do(Stage& stage, bool last) override;
		bool Begin(const Editor& editor, const Pointer& at, bool drag) override;
		Step On(const Editor& editor, const OperationInput& input) override;
		std::string Status(const Editor& editor) const override;
		std::vector<PropertyRow> Settings(const Editor& editor, Changed changed) override;

	private:
		void Follow(const Editor& editor, const Pointer& at);

		std::string class_;
		Id id_;
		Spot spot_;
		bool stands_ = false;
		bool placed_ = false;
		/// Set by hand after
		std::optional<math::Vector3d> origin_;
		math::Vector3d shown_;
		editor::Settings given_;
		std::optional<Box> size_;
	};

	/// The class new entities get
	std::string EntityClass(const Editor& editor);
	/// A prop with one of the browser's models, of the class the game takes it as
	std::unique_ptr<PlaceEntityOperation> PropWith(const Editor& editor, const std::string& model, const Spot& spot, bool stands);
	/// In the middle of the current view
	OperationPtr AddEntityAt(const Editor& editor);

	/// Hammer's Entity Tool: a click puts one on a surface. From a side it's a mark that Enter makes one of
	class EntityTool : public Handles
	{
	public:
		static constexpr const char* Name = "tool.entity";

		explicit EntityTool(Editor& editor);

		void Draw(const Editor& editor, const ViewState& view, const MarkColors& colors, ViewShapes& shapes) const override;
		bool Hover(const Editor&, const Pointer&) override { return false; }
		OperationPtr Grab(const Editor&, const Pointer&) override { return nullptr; }

		OperationPtr Drag(const Pointer& at);
		bool Click(const Pointer& at);
		bool Has() const { return mark_.has_value(); }
		void Make();
		void PutAway();

	private:
		void MarkAt(const Pointer& at);

		Editor& editor_;
		std::optional<math::Vector3d> mark_;
		math::Vector3d last_;
	};
}
