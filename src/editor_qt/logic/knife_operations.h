#pragma once

#include "editor/knife.h"
#include "editor_qt/logic/edge_operations.h"

#include <optional>
#include <string>
#include <vector>

namespace gmx::editor
{
	/// Cuts drawn over the mesh, made all at once when it's confirmed
	class KnifeOperation : public Operation
	{
	public:
		/// started: the first point is where the mouse is
		explicit KnifeOperation(bool started = false) : started_(started) {}

		std::string Name() const override { return "Knife"; }
		void Do(Stage& stage, bool last) override;
		bool Begin(const Editor& editor, const Pointer& at, bool drag) override;
		Step On(const Editor& editor, const OperationInput& input) override;
		std::string Status(const Editor& editor) const override;
		void Draw(const Editor& editor, const ViewState& view, const MarkColors& colors, ViewShapes& shapes) const override;
		bool Wraps() const override { return false; }
		std::vector<Hint> Hints() const override;

	private:
		enum class Angle
		{
			Free,
			Screen,
			Relative,
		};
		struct Cut
		{
			MeshPlace from, to;
			std::vector<FaceCut> parts;
			/// The first point of the row it's in
			MeshPlace start;
		};

		void Follow(const Editor& editor, const Pointer& at);
		/// The mouse turned to an angle or axis from the last point. False when it isn't
		bool Constrain(const EditedView& view, double& x, double& y) const;
		std::vector<FaceCut> PartsOf(const Editor& editor, const EditedView& view, const MeshPlace& from, const MeshPlace& to) const;
		void Press(const Editor& editor, const Pointer& at);
		void Add(const Editor& editor, const MeshPlace& to);
		void Undo();

		bool started_ = false;
		/// Held since the tool's first point
		bool drag_ = false;
		std::vector<Cut> cuts_;
		/// Where the next one goes on from, while there's one
		std::optional<MeshPlace> last_;
		MeshPlace start_;
		/// It has no cut from it yet
		bool fresh_ = false;
		/// Under the mouse, and what a cut there would be
		MeshPlace now_;
		std::vector<FaceCut> next_;
		Pointer at_;
		Pointer pressed_;
		bool through_ = false;
		Angle angle_ = Angle::Free;
		int axis_ = -1;
	};

	void AddKnifeCommands(Editor& editor);
}
