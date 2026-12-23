#pragma once

#include "editor/mesh_surface.h"
#include "editor/mesh_tree.h"
#include "editor_qt/logic/editor.h"
#include "editor_qt/logic/live_heights.h"
#include "editor_qt/logic/view_shapes.h"

#include <array>
#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace gmx::editor
{
	struct MeshMark
	{
		math::Vector3f place;
		ShapeColor color = 0;
	};
	enum class MarkKind
	{
		Faces,
		Lines,
		Dots,
	};
	enum class MarkLayer
	{
		/// Every mesh's edges
		Wire,
		/// Those of what's selected
		Selected,
		EditFaces,
		EditEdges,
		EditVertices,
		/// Of an operation, over everything
		Tool,
	};

	/// What draws meshes and marks (editor_view/view_api.h). Ids are from 1
	class MeshTarget
	{
	public:
		virtual int MakePlace(const math::Matrix3x4d& matrix) = 0;
		virtual void SetPlace(int place, const math::Matrix3x4d& matrix) = 0;
		virtual void FreePlace(int place) = 0;
		virtual int MakeMesh(int place, const math::Vector3d& corner, const std::string& material, const SurfacePart& part) = 0;
		virtual void FreeMesh(int mesh) = 0;
		virtual int MakeMarks(int place, const math::Vector3d& corner, MarkKind kind, MarkLayer layer, std::span<const MeshMark> marks) = 0;
		virtual void FreeMarks(int marks) = 0;

		/// A piece of a heightmap, let go of as a mesh. start is the heightmap's first point in the place, materials are four
		/// at most, the first one under the others, numbers which of the heightmap's each is
		virtual int MakeGround(int, const math::Vector3d& /*corner*/, const math::Vector3d& /*start*/, const std::vector<std::string>& /*materials*/, const std::vector<int>& /*numbers*/, const SurfacePart&) { return 0; }
		/// The chunks of a heightmap the compiled map has ground in, row by row. Empty for one it hasn't
		virtual std::vector<std::uint8_t> LevelGround(const GroundPlace&) { return {}; }
		/// A chunk's heights in it, row by row with its last row and column. Empty for one without ground
		virtual std::vector<float> LevelHeights(const GroundPlace&, int /*chunk*/) { return {}; }
		/// The compiled map only draws these of them. None for an empty span
		virtual void HideGround(const GroundPlace&, std::span<const std::uint8_t> /*shown*/) {}

	protected:
		~MeshTarget() = default;
	};

	/// Keeps a map's meshes at what draws them as they are, those an operation is changing included. Small ones near each
	/// other are together, big ones in pieces that change one by one
	class LiveMeshes
	{
	public:
		LiveMeshes(const Editor& editor, MeshTarget& target);
		~LiveMeshes();

		void SetColors(const MarkColors& colors);
		/// Takes what changed. Call it before the views are drawn. wires: a view shows meshes as only lines
		void Update(bool wires);
		LiveHeights& Heights() { return heights_; }

		/// Whether it's drawn here, not as a box
		bool Has(Id id) const { return where_.contains(id) || heights_.Has(id); }
		/// Whether its edges show that it's selected
		bool Outlined(Id id) const { return outlined_.contains(id); }

		/// Faces, past which a mesh is on its own
		static constexpr std::uint32_t Small = 512;
		static constexpr double CellSize = 2048.0;

	private:
		struct Cell
		{
			std::array<std::int64_t, 3> at{};
			/// Moves with what's dragged
			bool carried = false;
			std::vector<Id> objects;
			std::vector<int> meshes;
			int wires = 0;
			bool dirty = false;
		};
		using CellKey = std::pair<std::array<std::int64_t, 3>, bool>;
		struct Piece
		{
			std::vector<int> meshes;
			std::vector<int> marks;
			std::vector<std::uint32_t> faces;
		};
		struct Big
		{
			int place = 0;
			MeshPtr mesh;
			MeshLinksPtr links;
			std::vector<Piece> pieces;
			/// By face
			std::vector<std::uint32_t> pieceOf;
			std::vector<math::Vector3f> normals;
			std::vector<int> wires;
			/// Drawn with its parts marked
			MeshPartsPtr parts;
			bool edited = false;
			/// In Sculpt Mode, with its mask over it and edges by piece
			bool sculpted = false;
			bool wired = false;
			/// Its place turns it inside out
			bool mirrored = false;
		};
		/// What Update makes on other threads
		struct Made
		{
			std::vector<std::pair<std::string, SurfacePart>> parts;
			std::vector<MeshMark> wires;
		};

		void Clear();
		void Touch(Id id);
		void Place(const ObjectPtr& object);
		void Take(Id id);
		void MakeCells(bool wires);
		void UpdateBig(Id id, Big& big, const ObjectPtr& object, bool wires);
		void MakePieces(Big& big, std::span<const std::uint32_t> pieces, bool surfaces);
		void FreePiece(Piece& piece, bool surfaces);
		void MakeOutlines();
		void Free(std::vector<int>& meshes);
		math::Matrix3x4d CarriedBy(Id id) const;

		const Editor& editor_;
		MeshTarget& target_;
		LiveHeights heights_{editor_, target_};
		MarkColors colors_;
		int world_ = 0;
		int carry_ = 0;
		std::map<CellKey, Cell> cells_;
		std::unordered_map<Id, Big> bigs_;
		/// The cell each small one is in, none for a big one
		std::unordered_map<Id, Cell*> where_;
		std::unordered_set<Id> carried_;
		std::unordered_set<Id> outlined_;
		std::vector<int> outlines_;
		std::unordered_set<Id> changed_;
		bool all_ = true;
		bool wires_ = false;
		bool selection_ = true;
		std::uint64_t shown_ = 0;
	};
}
