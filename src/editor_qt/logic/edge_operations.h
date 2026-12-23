#pragma once

#include "editor/edge_tools.h"
#include "editor/mapping.h"
#include "editor_qt/logic/edited_view.h"
#include "editor_qt/logic/face_operations.h"
#include "editor_qt/logic/operation.h"
#include "editor_qt/logic/transform.h"
#include "editor_qt/logic/typed_numbers.h"

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace gmx::editor
{
	/// The mesh in Edit Mode as it is on the stage, for reading. Kept by the editor while it's the map's
	std::shared_ptr<const EditMesh> LinksOn(const Stage& stage);

	/// Moves parts of a mesh along the edges beside them, by the mouse
	class SlideOperation : public Operation
	{
	public:
		void Do(Stage& stage, bool last) override;
		bool Begin(const Editor& editor, const Pointer& at, bool drag) override;
		Step On(const Editor& editor, const OperationInput& input) override;
		std::string Status(const Editor& editor) const override;
		std::vector<Hint> Hints() const override;
		void Draw(const Editor& editor, const ViewState& view, const MarkColors& colors, ViewShapes& shapes) const override;
		std::vector<PropertyRow> Settings(const Editor& editor, Changed changed) override;

		const SlideHow& How() const { return how_; }

	protected:
		using Moved = std::vector<std::pair<std::uint32_t, math::Vector3d>>;

		/// Makes base_ and what slides in it
		virtual void Prepare(Stage& stage) = 0;
		/// Whether it has to be made again for the same mesh
		virtual bool Stale() const { return false; }
		/// Which way the mouse goes, from where it started
		virtual void Aim(const EditedView& view) = 0;
		virtual bool AimsAgain() const { return false; }
		/// The nearest factor that puts the active vertex on the grid
		virtual double OnGrid(double factor, const math::Matrix3x4d& matrix, double grid) const = 0;
		virtual Moved Places() const = 0;
		/// The active vertex's ways, for the lines
		virtual void DrawWays(const EditedView& view, const MarkColors& colors, ViewShapes& shapes) const = 0;

		SlideHow how_;
		/// What slides, null for nothing. Its corners have links_' numbers
		MeshPtr base_;
		MeshPartsPtr parts_;
		std::shared_ptr<const EditMesh> links_;
		/// On screen, for a factor of 1
		FlatLine::Point way_{0.0, 50.0};
		std::size_t active_ = 0;
		Pointer from_;
		/// Slower with Shift, so not always where the mouse is
		double x_ = 0.0;
		double y_ = 0.0;
		bool following_ = false;
		bool aimed_ = false;
		TypedNumbers typed_{1};

	private:
		void Follow(const Editor& editor);

		MeshPtr of_;
		Pointer last_;
		bool drag_ = false;
	};

	class EdgeSlideOperation : public SlideOperation
	{
	public:
		std::string Name() const override { return "Edge Slide"; }
		/// Whether the edges can
		static bool Can(const Editor& editor);

	protected:
		void Prepare(Stage& stage) override;
		void Aim(const EditedView& view) override;
		double OnGrid(double factor, const math::Matrix3x4d& matrix, double grid) const override;
		Moved Places() const override { return slide_.At(how_, active_); }
		void DrawWays(const EditedView& view, const MarkColors& colors, ViewShapes& shapes) const override;
		/// Runs beside each other go the same way. With a vertex its 1 is towards a place
		void Agree(std::uint32_t vertex = EditMesh::None, const math::Vector3d& towards = {});

		EdgeSlide slide_;

	private:
		void TurnTogether(std::uint32_t which);

		/// Runs that go together, by run
		std::vector<std::uint32_t> together_;
		/// Those of them that go the other way round
		std::vector<std::uint32_t> turned_;
	};

	/// The ring under the mouse first, then it slides
	class LoopCutOperation : public EdgeSlideOperation
	{
	public:
		LoopCutOperation() = default;
		/// In the middle of an edge's ring, without the mouse
		explicit LoopCutOperation(std::uint32_t edge) : edge_(edge) {}

		std::string Name() const override { return "Loop Cut and Slide"; }
		bool Begin(const Editor& editor, const Pointer& at, bool drag) override;
		Step On(const Editor& editor, const OperationInput& input) override;
		std::string Status(const Editor& editor) const override;
		void Draw(const Editor& editor, const ViewState& view, const MarkColors& colors, ViewShapes& shapes) const override;
		std::vector<PropertyRow> Settings(const Editor& editor, Changed changed) override;

		/// The lines that cuts from an edge make, over a view
		static void DrawLines(const EditedView& view, const EditMesh& mesh, std::uint32_t edge, int cuts, double smoothness, const MarkColors& colors, ViewShapes& shapes);
		/// The edge under the mouse, or None
		static std::uint32_t EdgeUnder(const Editor& editor, const Pointer& at);

		void Do(Stage& stage, bool last) override;

	protected:
		void Prepare(Stage& stage) override;
		bool Stale() const override { return made_ != std::tuple(edge_, cuts_, smoothness_); }

	private:
		std::uint32_t edge_ = EditMesh::None;
		int cuts_ = 1;
		double smoothness_ = 0.0;
		/// The mouse is still picking the edge
		bool choosing_ = false;
		std::tuple<std::uint32_t, int, double> made_{EditMesh::None, 0, 0.0};
		TypedNumbers count_{1};
	};

	class VertexSlideOperation : public SlideOperation
	{
	public:
		std::string Name() const override { return "Vertex Slide"; }

	protected:
		void Prepare(Stage& stage) override;
		void Aim(const EditedView& view) override;
		bool AimsAgain() const override { return how_.clamp; }
		double OnGrid(double factor, const math::Matrix3x4d& matrix, double grid) const override;
		Moved Places() const override { return slide_.At(how_, active_); }
		void DrawWays(const EditedView& view, const MarkColors& colors, ViewShapes& shapes) const override;

	private:
		VertexSlide slide_;
		/// The mouse's way in the mesh
		math::Vector3d towards_;
	};

	/// Changes the mesh, then moves what's selected after with the mouse, as one
	class MovedOperation : public Operation
	{
	public:
		/// The kind that's picked after it, nullopt for nothing done
		using Fn = std::function<std::optional<PartKind>(EditMesh& mesh, const Stage& stage)>;
		MovedOperation(std::string name, Fn fn) : name_(std::move(name)), fn_(std::move(fn)) {}

		std::string Name() const override { return name_; }
		void Do(Stage& stage, bool last) override;
		bool Begin(const Editor& editor, const Pointer& at, bool drag) override { return move_.Begin(editor, at, drag); }
		Step On(const Editor& editor, const OperationInput& input) override { return move_.On(editor, input); }
		std::string Status(const Editor& editor) const override { return move_.Status(editor); }
		std::vector<Hint> Hints() const override { return move_.Hints(); }
		void Draw(const Editor& editor, const ViewState& view, const MarkColors& colors, ViewShapes& shapes) const override { move_.Draw(editor, view, colors, shapes); }
		std::vector<PropertyRow> Settings(const Editor& editor, Changed changed) override { return move_.Settings(editor, std::move(changed)); }

	private:
		std::string name_;
		Fn fn_;
		MoveOperation move_;
		MeshPtr of_;
		MeshPtr base_;
		MeshPartsPtr parts_;
	};

	/// Parts of the mesh in Edit Mode made objects of their own
	class SeparateOperation : public Operation
	{
	public:
		enum class By
		{
			Selection,
			Material,
			LooseParts,
		};

		explicit SeparateOperation(By by) : by_(by) {}

		std::string Name() const override { return "Separate"; }
		void Do(Stage& stage, bool last) override;

	private:
		By by_;
		/// The same each time it's done again
		std::vector<Id> ids_;
	};

	/// In texels, by a material's name
	TextureSizes SizesIn(const Editor& editor);

	/// Makes a toolbar button switch to its tool
	void UseTool(Editor& editor, const char* id);
	/// Edit Mode's commands for vertices, edges and uvs, and the tools for them
	void AddEdgeCommands(Editor& editor);
	// What X, M, P and U open
	Menu DeleteMenu();
	Menu MergeMenu();
	Menu SeparateMenu();
	Menu UnwrapMenu();
}
