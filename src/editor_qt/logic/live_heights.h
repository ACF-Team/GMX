#pragma once

#include "editor/terrain.h"
#include "editor_qt/logic/editor.h"
#include "editor_qt/logic/view_shapes.h"

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace gmx::editor
{
	class MeshTarget;
	struct MeshMark;
	struct SurfacePart;

	/// A heightmap as the compiled map knows it again
	struct GroundPlace
	{
		/// Its first point, in the world
		math::Vector3d start;
		int pointsX = 0;
		int pointsY = 0;
	};

	/// Keeps a map's heightmaps at what draws them as they are, those an operation is changing included. In square pieces,
	/// each as fine as the nearest view needs it. Chunks the compiled map has as they are it draws itself
	class LiveHeights
	{
	public:
		LiveHeights(const Editor& editor, MeshTarget& target) : editor_(editor), target_(target) {}
		~LiveHeights();

		void Clear();
		/// Something about the object changed
		void Touch(Id id);
		/// Draws them for this view too
		void See(const ViewState& view, const Camera& camera);
		/// Once the compiled map is another one, with what it was made from
		void SetLevel(Table objects);
		void Update(bool wires, const MarkColors& colors);

		bool Has(Id id) const { return grounds_.contains(id); }

		/// Cells along a piece's side
		static constexpr int Cells = 64;

	private:
		/// In pieces of its level from the heightmap's first
		struct Key
		{
			int level = 0;
			int x = 0;
			int y = 0;

			auto operator<=>(const Key&) const = default;
		};
		struct Piece
		{
			int mesh = 0;
			int wires = 0;
			bool stale = false;
		};
		struct Eye
		{
			Camera camera;
			int height = 1;
			std::uint64_t seen = 0;
		};
		struct Ground
		{
			ObjectPtr object;
			HeightmapPtr heightmap;
			GroundSize size;
			std::vector<std::string> materials;
			TileIndex tiles;
			std::vector<std::pair<float, float>> ranges;
			int place = 0;
			std::unique_ptr<const math::Matrix3x4d> matrix;
			int top = 0;
			std::map<Key, Piece> pieces;
			/// Chunks the compiled map draws, empty for none
			int chunkCells = 128;
			int chunksX = 0;
			int chunksY = 0;
			std::vector<std::uint8_t> levels;
			/// By chunk, how far roads moved its points in the compiled map, for one that changed since
			std::map<int, std::vector<float>> moved;
			/// Chunks to be made again
			std::vector<int> others;
			bool stale = true;
		};
		struct Made
		{
			std::vector<std::size_t> used;
			math::Vector3d corner;
			std::unique_ptr<SurfacePart> part;
			std::vector<MeshMark> wires;
		};
		class Totals;

		void Drop(Ground& ground, bool place);
		void Free(const Piece& piece);
		void Take(Id id, Ground& ground);
		static GroundPlace PlaceOf(const Ground& ground);
		std::vector<float> MovedIn(const Ground& ground, const GroundPlace& place, const ObjectPtr& was, int chunk) const;
		/// Leaves out what the compiled map has. What changed there
		PointRect AskLevel(Ground& ground);
		PointRect RectOf(const Ground& ground, const Key& key) const;
		bool Covered(const Ground& ground, int x, int y) const { return !ground.levels.empty() && ground.levels[static_cast<std::size_t>(y / ground.chunkCells * ground.chunksX + x / ground.chunkCells)]; }
		bool AllCovered(const Ground& ground, const PointRect& rect) const;
		bool IsWanted(const Ground& ground, const Key& key) const;
		/// The pieces to be had, from a piece down
		void Want(const Ground& ground, const Key& key, std::vector<Key>& out) const;
		void Change(Ground& ground, const Key& key, int& left, std::vector<Key>& gone, std::vector<Key>& come);
		Made Make(const Ground& ground, const Key& key, Totals& totals, const MarkColors* wires) const;

		const Editor& editor_;
		MeshTarget& target_;
		std::map<Id, Ground> grounds_;
		std::unordered_map<const ViewState*, Eye> eyes_;
		std::optional<Table> level_;
		std::uint64_t updates_ = 0;
		bool wires_ = false;
	};
}
