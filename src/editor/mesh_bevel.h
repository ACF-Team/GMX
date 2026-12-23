#pragma once

#include "editor/edit_mesh.h"
#include "editor/mesh_offsets.h"

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

namespace gmx::editor
{
	/// How a round corner is filled
	struct BevelGrid;

	/// Selected edges or vertices cut off a mesh. Made once, then given its size as often as needed.
	/// An edge needs two faces that agree on the front, others stay as they are
	class Bevel
	{
	public:
		static constexpr int MostSegments = 32;
		enum class Width
		{
			/// From the edge to where it starts, along each face
			Offset,
			/// Across the new face
			Width,
			/// From the edge straight down to the new face
			Depth,
			/// Of the edges next to it
			Percent,
		};
		struct Options
		{
			bool vertices = false;
			int segments = 1;
			/// 0.5 is round, 0.25 flat, less goes in, 1 is square
			double profile = 0.5;
			Width kind = Width::Offset;

			bool operator==(const Options&) const = default;
		};
		Bevel(EditMesh mesh, const Options& options);

		bool Any() const { return !moved_.empty(); }
		EditMesh& Mesh() { return mesh_; }
		/// With clamp it stops where edges meet. material is -1 for the one beside it
		void Set(double amount, bool clamp = true, int material = -1);
		/// The most it can be before faces cross
		double Limit();
		/// Whether it stopped at the limit
		bool Met() const { return met_; }
		/// Vertices that met made one. It can't be set again after
		void Finish();

	private:
		/// Everything goes straight out from where its vertex was
		struct Moved
		{
			std::uint32_t vertex;
			math::Vector3d from;
			/// For an amount of 1
			math::Vector3d way;
		};
		/// An edge that's cut off
		struct Cut
		{
			/// The face that has it from the first to the second vertex, and the other one
			std::array<std::uint32_t, 2> copies;
			std::array<std::uint32_t, 2> vertices;
			/// Between its faces, below 0 where it goes in
			double bend = 0.0;
			/// What it ends in at both vertices, from the first face to the second. The vertex itself each time where it ends
			/// in a tip
			std::array<std::vector<std::uint32_t>, 2> ends;
			std::vector<std::uint32_t> faces;
		};
		/// A face with other corners
		struct Rebuilt
		{
			std::uint32_t face;
			std::uint32_t copy;
			/// The copy's, or None for a new one
			std::vector<std::uint32_t> corners;
			std::vector<std::uint32_t> vertices;
		};
		/// What fills the hole where cuts meet
		struct Corner
		{
			std::vector<std::uint32_t> copies;
			std::vector<std::uint32_t> around;
			std::vector<std::uint32_t> faces;
		};
		/// What becomes of the faces while it's worked out
		struct Plans;
		/// What's round one vertex before it's in the mesh
		struct Draft;

		double FarOf(std::uint32_t cut) const;
		/// With even every cut there is as far
		void CutEdges(std::uint32_t v, std::vector<std::uint32_t> corners, bool closed, Plans& plans, bool even = false);
		void CutVertex(std::uint32_t v, const std::vector<std::uint32_t>& corners, Plans& plans);
		/// Whether the faces at these corners are all nearly on one plane
		bool IsGentle(std::span<const std::uint32_t> corners) const;
		/// Fills its holes, as round as they can be without going through anything. False when nothing fits. sure: only the
		/// holes have to be looked at. gentle: not even those
		bool Settle(std::uint32_t v, Draft& draft, bool sure, bool gentle) const;
		/// Whether what's round the vertex goes through itself
		bool Crosses(std::uint32_t v, const Draft& draft) const;
		void Put(std::uint32_t v, Draft& draft, Plans& plans);
		void Fill(std::uint32_t v, const Draft& draft, std::size_t which);
		/// Straight on from the bevels
		std::vector<math::Vector3d> PlaceSmooth(const Draft& draft, std::size_t which, const BevelGrid& grid, std::span<const math::Vector3d> around) const;
		/// On what's round over all of the corner's faces at once, a part of a sphere for a box. Only where its edges all bend
		/// the same way
		bool PlaceConvex(const Draft& draft, std::size_t which, const BevelGrid& grid, std::span<const math::Vector3d> around, std::vector<math::Vector3d>& inside) const;
		void Rebuild(Plans& plans, std::span<const std::uint32_t> touched);
		std::uint32_t CopyOf(std::uint32_t f, Plans& plans);
		std::uint32_t AddMoved(std::uint32_t v, const math::Vector3d& way);
		/// With what other faces have on its sides
		std::uint32_t AddFace(std::span<const std::uint32_t> vertices, std::uint32_t like);

		double LimitOf(const Rebuilt& face, double most) const;
		void DressCut(const Cut& cut, int material);
		void DressCorner(const Corner& corner, int material);

		EditMesh mesh_;
		Options options_;
		double power_ = 2.0;
		/// How far each point of a side is towards both of its ends: the profile, one that stays off the corner, a line
		std::vector<std::array<double, 2>> full_, blunt_, flat_;
		std::vector<Moved> moved_;
		std::unordered_map<std::uint32_t, std::uint32_t> movedAt_;
		/// Vertices other faces have between two of a new one's
		std::map<std::pair<std::uint32_t, std::uint32_t>, std::vector<std::uint32_t>> between_;
		std::uint32_t firstNew_ = 0;
		std::vector<Cut> cuts_;
		std::vector<Corner> corners_;
		std::vector<Rebuilt> rebuilt_;
		std::vector<FaceCopy> copies_;
		std::optional<double> limit_;
		double used_ = 0.0;
		bool met_ = false;
	};
}
