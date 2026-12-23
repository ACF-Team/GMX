#pragma once

#include "editor/mesh_tree.h"
#include "editor_qt/logic/editor.h"
#include "editor_qt/logic/view_shapes.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <utility>

namespace gmx::editor
{
	/// The mesh in Edit Mode as a view has it. Points are the mesh's own, places in the view are in pixels from its middle,
	/// right and down positive
	class EditedView
	{
	public:
		static constexpr std::uint32_t None = ~0u;

		/// Nullopt without a mesh
		static std::optional<EditedView> Of(const Editor& editor, const ViewState& view);

		Camera::Seen See(const math::Vector3d& point) const { return camera_.See(World(point), height_); }
		/// Not behind where it's seen from
		bool InFront(const Camera::Seen& seen) const { return camera_.orthographic || seen.depth > 1.0e-3; }
		/// The part of a line that's in front
		std::optional<std::pair<FlatLine::Point, FlatLine::Point>> SeeLine(math::Vector3d a, math::Vector3d b) const;
		Ray RayAt(double x, double y) const;
		/// Where a ray passes nearest to a line, from 0 at its start to 1
		static double AlongLine(const Ray& ray, const math::Vector3d& a, const math::Vector3d& b);

		math::Vector3d World(const math::Vector3d& point) const;
		math::Vector3d Own(const math::Vector3d& point) const;
		math::Vector3d OwnWay(const math::Vector3d& way) const;
		/// How long a pixel is there, in the mesh's units
		double PixelAt(const math::Vector3d& point) const;

		/// What's behind faces isn't there, unless it's seen through
		bool Shows(const math::Vector3d& point, std::uint32_t vertex = None, std::uint32_t other = None) const;
		std::optional<MeshHit> FaceAt(double x, double y) const { return Tree().Cast(RayAt(x, y), {mesh_.get(), true}); }
		struct Nearest
		{
			std::uint32_t which = None;
			/// In pixels
			double away = 0.0;
			/// Along an edge
			double t = 0.0;
			math::Vector3d at;
		};
		/// As near as so many pixels. which is None for nothing. good says which count, null for all
		Nearest VertexAt(double x, double y, double reach, const std::function<bool(std::uint32_t)>& good = {}) const;
		Nearest EdgeAt(double x, double y, double reach, const std::function<bool(std::uint32_t)>& good = {}) const;

		/// Of what it's seen from, for the mesh's tree
		const Eye& From() const { return eye_; }
		/// Whether what's behind faces shows
		bool Through() const { return through_; }
		/// How big what's over it is drawn
		double Scale() const { return scale_; }
		const MeshPtr& Mesh() const { return mesh_; }
		/// Made when it's first asked for
		const MeshTree& Tree() const;
		const math::Matrix3x4d& Matrix() const { return space_->world; }

	private:
		/// From the mesh to the world and back
		struct Space
		{
			math::Matrix3x4d world;
			math::Matrix3x4d own;
		};

		EditedView() = default;

		Region Around(double x, double y, double reach) const;

		Camera camera_;
		int height_ = 1;
		double scale_ = 1.0;
		MeshPtr mesh_;
		mutable MeshTreePtr tree_;
		std::shared_ptr<const Space> space_;
		Eye eye_;
		bool through_ = false;
	};

	/// A small filled square
	FlatLine DotAt(double x, double y, double size, ShapeColor color);
}
