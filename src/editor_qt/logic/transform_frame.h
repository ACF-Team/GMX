#pragma once

#include "editor_qt/logic/editor.h"
#include "editor_qt/logic/motion.h"

#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace gmx::editor
{
	/// What the Transform Orientations menu has
	namespace orientations
	{
		inline constexpr const char* Global = "Global";
		inline constexpr const char* Local = "Local";
		inline constexpr const char* Normal = "Normal";
		inline constexpr const char* View = "View";
	}
	/// What the Pivot Point menu has
	namespace pivots
	{
		inline constexpr const char* Bounds = "Bounding Box Center";
		inline constexpr const char* Cursor = "3D Cursor";
		inline constexpr const char* Individual = "Individual Origins";
		inline constexpr const char* Median = "Median Point";
		inline constexpr const char* Active = "Active Element";
	}

	/// Around where something turns and scales, and along what
	struct TransformFrame
	{
		math::Vector3d pivot;
		AxisSet axes = WorldAxes;
	};

	AxisSet AxesOf(const Placement& placement);
	/// Right, up and towards the eye
	AxisSet AxesOf(const Camera& camera);
	/// Z out of what's selected and Y along it, in the world
	AxisSet NormalOf(const hammermesh::MeshData& mesh, const MeshParts& parts, const Placement& placement);
	/// For what's selected. The camera is for the view's own, null for the world's then
	AxisSet AxesFor(const Editor& editor, std::string_view orientation, const Camera* camera);

	/// Around all that's selected, exactly unless it's a lot
	Box SelectionBox(const Editor& editor, const std::vector<ObjectPtr>& objects);
	/// The middle of what's selected, for individual origins too. None for nothing selected
	std::optional<math::Vector3d> PivotFor(const Editor& editor, std::string_view pivot);

	/// The middle of a mesh's selected vertices, in the world
	math::Vector3d MedianOf(const hammermesh::MeshData& mesh, const MeshParts& parts, const math::Matrix3x4d& matrix);

	/// Parts of a mesh that are joined by selected edges
	struct Islands
	{
		/// One for each of the vertices
		std::vector<std::uint32_t> of;
		std::vector<math::Vector3d> middles;
	};
	Islands IslandsOf(const hammermesh::MeshData& mesh, const MeshParts& parts, const std::vector<std::uint32_t>& vertices, const math::Matrix3x4d& matrix);

	/// Frames as they're drawn again and again, worked out when what they're of changed
	class KeptFrame
	{
	public:
		/// None for nothing selected
		std::optional<TransformFrame> Of(const Editor& editor, const ViewState& view) const;

	private:
		struct Key
		{
			const Document* map = nullptr;
			std::uint64_t state = 0;
			std::uint64_t selection = 0;
			MeshPartsPtr parts;
			std::string orientation;
			std::string pivot;
			math::Vector3d cursor;

			bool operator==(const Key&) const = default;
		};
		mutable Key key_;
		mutable std::optional<TransformFrame> frame_;
	};
}
