#pragma once

#include "editor/face_tools.h"
#include "editor/mesh_bevel.h"
#include "editor_qt/logic/operation.h"
#include "editor_qt/logic/transform.h"
#include "editor_qt/logic/typed_numbers.h"

#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace gmx::editor
{
	/// The commands, keys and tools for faces in Edit Mode: extrude, inset, bevel, filling, cleaning up and shading
	void AddFaceCommands(Editor& editor);

	/// Changes what's selected in the mesh in Edit Mode at once
	class MeshEdit : public Operation
	{
	public:
		/// False when nothing came of it
		using Fn = std::function<bool(EditMesh& mesh, const Stage& stage)>;
		using Rows = std::function<std::vector<PropertyRow>(const Changed& changed)>;
		MeshEdit(std::string name, Fn fn, Rows rows = nullptr) : name_(std::move(name)), fn_(std::move(fn)), rows_(std::move(rows)) {}

		std::string Name() const override { return name_; }
		void Do(Stage& stage, bool last) override;
		bool Begin(const Editor&, const Pointer&, bool) override { return false; }
		std::vector<PropertyRow> Settings(const Editor&, Changed changed) override { return rows_ ? rows_(changed) : std::vector<PropertyRow>(); }

	private:
		std::string name_;
		Fn fn_;
		Rows rows_;
	};

	/// Pulls what's selected out, faces along their normal
	class ExtrudeOperation : public Operation
	{
	public:
		/// push goes along each vertex's normal
		ExtrudeOperation(Extrusion::Kind kind, bool push) : kind_(kind), push_(push) {}

		std::string Name() const override;
		void Do(Stage& stage, bool last) override;
		bool Begin(const Editor& editor, const Pointer& at, bool drag) override;
		Step On(const Editor& editor, const OperationInput& input) override { return move_.On(editor, input); }
		std::string Status(const Editor& editor) const override { return move_.Status(editor); }
		std::vector<Hint> Hints() const override { return move_.Hints(); }
		void Draw(const Editor& editor, const ViewState& view, const MarkColors& colors, ViewShapes& shapes) const override { move_.Draw(editor, view, colors, shapes); }
		std::vector<PropertyRow> Settings(const Editor& editor, Changed changed) override;

	private:
		Extrusion::Kind kind_;
		bool push_;
		bool even_ = true;
		MoveOperation move_;
		std::array<math::Vector3d, 3> axes_;
		math::Vector3d pivot_;
		bool alongNormal_ = false;
		/// Where it was made from
		MeshPtr from_;
		std::optional<Extrusion> made_;
	};

	/// A distance by how far the mouse goes from the middle of what's selected, or towards it
	class PullDistance
	{
	public:
		/// False when there's no view to do it in
		bool Begin(const Editor& editor, const Pointer& at);
		/// How much farther from the middle it is than at the start, in the world. Slower with Shift
		void Follow(const Pointer& at);
		/// From here on
		void Restart();
		double Pixels() const { return pixels_; }
		double Units() const { return pixels_ * units_; }
		/// From the middle to the mouse
		void Draw(const ViewState& view, const MarkColors& colors, ViewShapes& shapes) const;
		const math::Vector3d& Middle() const { return middle_; }

	private:
		double Far() const;

		math::Vector3d middle_;
		const ViewState* view_ = nullptr;
		double middleX_ = 0.0, middleY_ = 0.0;
		double x_ = 0.0, y_ = 0.0;
		Pointer last_;
		double start_ = 0.0;
		double pixels_ = 0.0;
		double units_ = 1.0;
	};

	class InsetOperation : public Operation
	{
	public:
		struct Kept
		{
			Inset::Options options;
			bool even = true;
			bool rail = false;
			bool rim = false;
		};
		/// kept is what it's like the next time
		explicit InsetOperation(std::shared_ptr<Kept> kept) : kept_(std::move(kept)), settings_(*kept_) {}

		std::string Name() const override { return "Inset Faces"; }
		void Do(Stage& stage, bool last) override;
		bool Begin(const Editor& editor, const Pointer& at, bool drag) override;
		Step On(const Editor& editor, const OperationInput& input) override;
		std::string Status(const Editor& editor) const override;
		std::vector<Hint> Hints() const override;
		void Draw(const Editor& editor, const ViewState& view, const MarkColors& colors, ViewShapes& shapes) const override;
		std::vector<PropertyRow> Settings(const Editor& editor, Changed changed) override;

	private:
		std::shared_ptr<Kept> kept_;
		Kept settings_;
		double thickness_ = 0.0;
		double depth_ = 0.0;
		double before_ = 0.0;
		bool deep_ = false;
		bool drag_ = false;
		double scale_ = 1.0;
		PullDistance pull_;
		TypedNumbers typed_{2};
		MeshPtr from_;
		std::optional<Inset> made_;
		Inset::Options madeWith_;
	};

	class BevelOperation : public Operation
	{
	public:
		struct Kept
		{
			Bevel::Options options;
			bool clamp = true;
			int material = -1;
		};
		BevelOperation(std::shared_ptr<Kept> kept, bool vertices) : kept_(std::move(kept)), settings_(*kept_) { settings_.options.vertices = vertices; }

		std::string Name() const override { return "Bevel"; }
		void Do(Stage& stage, bool last) override;
		bool Begin(const Editor& editor, const Pointer& at, bool drag) override;
		Step On(const Editor& editor, const OperationInput& input) override;
		std::string Status(const Editor& editor) const override;
		std::vector<Hint> Hints() const override;
		void Draw(const Editor& editor, const ViewState& view, const MarkColors& colors, ViewShapes& shapes) const override;
		std::vector<PropertyRow> Settings(const Editor& editor, Changed changed) override;

	private:
		/// What the mouse and typed numbers are for
		enum class Sets
		{
			Width,
			Profile,
			Segments,
		};

		std::shared_ptr<Kept> kept_;
		Kept settings_;
		double amount_ = 0.0;
		Sets sets_ = Sets::Width;
		double before_ = 0.0;
		bool drag_ = false;
		double scale_ = 1.0;
		PullDistance pull_;
		TypedNumbers typed_{1};
		MeshPtr from_;
		std::optional<Bevel> made_;
		Bevel::Options madeWith_;
	};
}
