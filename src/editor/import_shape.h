#pragma once

#include "editor/import_text.h"
#include "editor/object.h"

#include <array>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

/// Shapes around an object's own origin, and brushes as meshes
namespace gmx::editor
{
	/// Finds where the origin of some positions goes: the middle of their box, a little rounded, where every position less
	/// the origin gives the very same doubles back when it's added again. Along an axis where it can't, 0, which always does
	class Middle
	{
	public:
		void Box(double x, double y, double z)
		{
			Grow(0, x);
			Grow(1, y);
			Grow(2, z);
		}
		/// Once each position is in the box
		void Pick();
		/// Then each position again
		void Check(double x, double y, double z)
		{
			Check(0, x);
			Check(1, y);
			Check(2, z);
		}
		math::Vector3d Origin() const { return {origin_[0], origin_[1], origin_[2]}; }

	private:
		void Grow(int axis, double value)
		{
			low_[axis] = value < low_[axis] ? value : low_[axis];
			high_[axis] = value > high_[axis] ? value : high_[axis];
		}
		void Check(int axis, double value)
		{
			if (origin_[axis] + (value - origin_[axis]) != value)
				origin_[axis] = 0.0;
		}

		std::array<double, 3> low_{std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity()};
		std::array<double, 3> high_{-std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity()};
		std::array<double, 3> origin_{};
	};

	/// Moves a mesh to around an origin, its brush mappings with it
	void MoveTo(hammermesh::MeshData& mesh, const math::Vector3d& origin);
	math::Vector3d MiddleOf(const hammermesh::MeshData& mesh);
	math::Vector3d MiddleOf(const hammermesh::CurveData& curve);
	math::Vector3d MiddleOf(const hammermesh::MeshInstancing& copies);

	/// Where a brush mapping's texture starts once the mesh is around an origin. Whole textures of up to MostTexels are
	/// left out, a float has no room for them far from 0
	inline constexpr double MostTexels = 16384.0;
	float MovedShift(const double axis[3], double shift, double scale, const math::Vector3d& origin);

	/// Solids put together as one mesh
	class BrushMesh
	{
	public:
		/// The faces a side became. A displacement's are more than one
		struct Faces
		{
			std::uint32_t first = 0;
			std::uint32_t count = 0;
		};
		struct Solid
		{
			/// One each side, in order. No faces for one that isn't on the solid
			std::vector<Faces> sides;
			bool closed = false;
			/// Its displacements are all that's in the mesh
			bool displaced = false;
		};

		/// Nothing when the sides don't close anything in, and the mesh is as it was
		std::optional<Solid> Add(const vmf::Items& items, vmf::Range solid);

		bool Empty() const { return positions_.empty(); }
		math::Vector3d Origin() const;
		/// The middle of the brushes that say where their entity turns, as vbsp takes them
		std::optional<math::Vector3d> OriginBrush() const { return originBrush_; }
		hammermesh::MeshData Take(const math::Vector3d& origin);

	private:
		struct Side;

		std::uint32_t MaterialOf(std::string_view name);
		void AddFace(const Side& side, const std::vector<std::uint32_t>& corners);
		void AddDisplacement(const Side& side, const std::vector<math::Vector3d>& corners);

		std::vector<math::Vector3d> positions_;
		std::vector<std::uint8_t> alphas_;
		std::vector<std::string> materials_;
		std::vector<std::uint32_t> faceFirst_, faceSize_, faceMaterials_, smoothing_;
		std::vector<std::int32_t> lightmapScales_;
		std::vector<std::uint32_t> corners_;
		std::vector<hammermesh::Float2> uvs_;
		// their shifts are put in once the origin is known
		std::vector<hammermesh::FaceMapping> mappings_;
		struct Texture
		{
			std::array<double, 4> u{}, v{};
			std::array<double, 2> scale{};
		};
		std::vector<Texture> textures_;
		std::optional<math::Vector3d> originBrush_;
	};

	/// Whether a side's key or chunk is all in the mesh Add makes. One in a displacement's dispinfo with inDisplacement
	bool InBrushMesh(std::string_view key, bool inDisplacement);
}
