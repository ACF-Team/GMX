#pragma once

#include "editor/edit_mesh.h"
#include "editor/region.h"
#include "editor_qt/logic/make_view.h"
#include "editor_qt/logic/operation.h"

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <vector>

namespace gmx::editor
{
	/// What's kept of something that's cut. The front is where the plane's normal goes
	enum class ClipSide
	{
		Front,
		Back,
		Both,
	};

	/// Cuts a mesh's faces along a plane in the world. What's cut open is closed with new faces when it's filled and only
	/// one side is kept. only: just these faces. Whether anything changed
	bool Clip(EditMesh& mesh, const Placement& placement, const Plane& plane, ClipSide keep, bool fill, const std::vector<std::uint32_t>* only = nullptr);

	/// Cuts the selected meshes, or in Edit Mode the selected faces
	class ClipOperation : public Operation
	{
	public:
		ClipOperation(const Plane& plane, ClipSide keep) : plane_(plane), keep_(keep) {}

		std::string Name() const override { return "Clip"; }
		void Do(Stage& stage, bool last) override;
		std::vector<PropertyRow> Settings(const Editor& editor, Changed changed) override;

	private:
		Plane plane_;
		ClipSide keep_;
		bool fill_ = true;
		/// The other half's, by the object it's cut from
		std::map<Id, Id> halves_;
	};

	/// Hammer's Clipping Tool: a line across a view, or over a surface, and Enter cuts along it
	class ClipTool : public Handles
	{
	public:
		static constexpr const char* Name = "tool.clip";

		explicit ClipTool(Editor& editor);

		void Draw(const Editor& editor, const ViewState& view, const MarkColors& colors, ViewShapes& shapes) const override;
		bool Hover(const Editor& editor, const Pointer& at) override;
		OperationPtr Grab(const Editor& editor, const Pointer& at) override;
		OperationPtr Drag(const Pointer& at);

		bool Has() const { return PlaneOf().has_value(); }
		void Make();
		void PutAway();
		ClipSide Keep() const { return keep_; }
		void NextSide();

	private:
		struct Line
		{
			math::Vector3d from;
			math::Vector3d to;
			/// What the cut goes along with the line
			math::Vector3d into;
			/// What it was drawn over, none for nothing
			Id on;
		};
		using End = math::Vector3d Line::*;
		std::optional<Plane> PlaneOf() const;
		math::Vector3d PlaceOf(const Pointer& at, const math::Vector3d& near) const;
		OperationPtr Pull(End end, std::optional<Line> was);
		End EndAt(const Pointer& at) const;
		void Show();
		/// Where the plane goes through what's selected, and what's dropped of it
		struct Section
		{
			Plane plane;
			ClipSide keep = ClipSide::Front;
			std::uint64_t selection = 0;
			std::uint64_t state = 0;
			MeshPartsPtr parts;
			std::vector<std::pair<math::Vector3d, math::Vector3d>> cut;
			std::vector<std::pair<math::Vector3d, math::Vector3d>> dropped;
		};
		const Section& SectionOf(const Plane& plane) const;

		Editor& editor_;
		std::optional<Line> line_;
		ClipSide keep_ = ClipSide::Front;
		End hot_ = nullptr;
		mutable std::optional<Section> section_;
	};
}
