#pragma once

#include "gmx/level/sweeps.h"
#include "gmx/level/triangle_boxes.h"
#include "gmx/math/vector.h"
#include "gmx/partition/spatial_grid.h"
#include "gmx/liquid/area.h"
#include "gmx/liquid/moves.h"
#include "gmx/liquid/surface.h"

#include "gmxmaplib.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

// A GMX map (gmxmap.h) loaded: its lumps as records, its meshes packed (MeshGeometry), and lookups over its tiles and
// heightmap chunks.
// A heightmap's cells are split from their point (0, 0) to (1, 1): a cell is the triangle on the x side of that
// diagonal and the one on the y side

namespace gmx::level
{
	/// A heightmap: where it is, and the materials its chunks' slots name
	struct Heightmap
	{
		gmxmap::Heightmap record;
		/// MATERIALS, by slot
		std::vector<std::uint32_t> slots;
		math::Vector3d origin;
		/// Its x, y and up
		std::array<math::Vector3d, 3> axes;
		/// Up close to the world's: its ground is met straight down
		bool upright = false;

		/// Point (i, j) at height h along its up, in the world. i and j can be between points
		math::Vector3d Point(double i, double j, double h) const
		{
			return origin + axes[0] * (i * record.spacing[0]) + axes[1] * (j * record.spacing[1]) + axes[2] * h;
		}
		/// A world point as (i, j, h)
		math::Vector3d Local(const math::Vector3d& world) const
		{
			auto d = world - origin;
			return {math::Dot(d, axes[0]) / record.spacing[0], math::Dot(d, axes[1]) / record.spacing[1], math::Dot(d, axes[2])};
		}
	};

	/// A heightmap chunk, its data read where it lies in the level's chunk bytes
	struct Chunk
	{
		gmxmap::HeightmapChunk record;
		gmxmap::ChunkView view;
		/// What it reaches in the world
		partition::Bounds bounds;
	};

	/// Which of a map's two lights a load reads: none, or vrad's LDR or HDR one
	enum class LightRange
	{
		None,
		Ldr,
		Hdr,
	};

	/// What decides the light range when a map loads: the client's renderer, by its HDR mode. Without one, none
	void SetLightRangeSource(LightRange (*source)());
	LightRange CurrentLightRange();

	/// The lighting lumps a load in that range leaves unread
	std::array<bool, gmxmap::LumpCount> UnreadLightLumps(LightRange range);

	/// What a load keeps of the map's vertices: all of them for drawing, or their shapes alone (a dedicated server)
	enum class VertexUse
	{
		Drawn,
		Shape,
	};

	/// A vertex as collision and traces take it: from its tile's corner, and its normal (gmxmap::PackNormal)
	struct ShapeVertex
	{
		float position[3];
		std::uint32_t normal;
	};

	/// The light a map has, in one range: what vrad baked, or a Realtime map's sun and sky
	struct Light
	{
		LightRange range = LightRange::None;
		/// The heightmap chunks', and the meshes' until the renderer takes them (TakeMeshLightmaps)
		mutable gmxmap::Lightmaps lightmaps;
		gmxmap::InstanceLight instances;
		/// Empty once loaded: the level keeps the samples by AmbientAt's grid
		gmxmap::Ambient ambient;
		std::vector<gmxmap::WorldLight> worldLights;
		/// LIGHTMAPS as the map stores it, for the meshes' lightmaps again once they're taken. Without its data it's read
		/// again by reread, from where entry says
		gmxmap::StoredLump stored;
		std::function<bool(gmxmap::StoredLump& stored)> reread;
		/// Whether the map has any: lightmaps for its heightmap chunks and meshes
		bool baked = false;

		/// The game lights it live (gmxmap::Realtime): only worldLights is read
		bool live = false;

		bool Baked() const { return baked; }
		/// Whether there's light to draw it by, an unlit map being fullbright
		bool Lit() const { return baked || (live && !worldLights.empty()); }

		/// The meshes' lightmaps, out of lightmaps the first time and from stored after, read again by reread when it has no
		/// data. Empty when stored doesn't read. Main thread
		std::vector<gmxmap::Lightmap> TakeMeshLightmaps() const;
	};

	/// Reads one of a map's lumps into out, as gmxmap::Load has them. False with why in error when it can't
	using LumpSource = std::function<bool(int lump, gmxmap::Bytes& out, std::string& error)>;

	/// Reads a stretch of one of a map's lumps as it's stored, as long as the level's there. False when it can't
	using StretchReader = std::function<bool(std::uint64_t offset, std::size_t length, std::vector<std::uint8_t>& out)>;
	/// A lump's, or an empty one for a lump that has to be held whole
	using StretchSource = std::function<StretchReader(int lump)>;

	struct Level
	{
		/// range: the light it reads. Each of map's lumps is let go of once it's read
		static std::expected<std::shared_ptr<Level>, std::string> Load(std::string name, gmxmap::Map map,
			LightRange range = LightRange::None, VertexUse use = VertexUse::Drawn);
		/// The same from lumps read as they're wanted, each let go of once it's read, so the big ones are never all held.
		/// entities: the stub's entity lump. stretches: RECIPE_DATA stays where it's kept and is read through its, a
		/// square's part at a time. Without one it's held whole
		static std::expected<std::shared_ptr<Level>, std::string> Load(std::string name, std::string entities, const LumpSource& lumps,
			LightRange range = LightRange::None, VertexUse use = VertexUse::Drawn, const StretchSource& stretches = {});

		std::string name;
		/// The stub's entity lump
		std::string entities;
		gmxmap::World world{};
		std::vector<std::string> strings;
		std::vector<gmxmap::Material> materials;
		std::vector<gmxmap::Tile> tiles;
		std::vector<Heightmap> heightmaps;
		std::vector<Chunk> chunks;
		/// HEIGHTMAP_CHUNKS as read, which the chunks' views point into
		gmxmap::Bytes chunkBytes;
		/// The shapes of MESHES' and MODEL_MESHES' vertices, by their place in VERTICES. The rest of them, and LOD_MESHES'
		/// vertices, come from MeshGeometry
		std::vector<ShapeVertex> shapeVertices;
		/// MESHES' and MODEL_MESHES' indices, by their place in INDICES. LOD_MESHES' come from MeshGeometry
		std::vector<std::uint16_t> indices;
		std::vector<gmxmap::Mesh> meshes;
		std::vector<gmxmap::Model> models;
		std::vector<gmxmap::Mesh> modelMeshes;
		std::vector<gmxmap::Hull> hulls;
		gmxmap::HullData hullData;
		std::vector<gmxmap::Piece> pieces;
		std::vector<gmxmap::Instance> instances;
		/// Its level liquids: SEAS, then what a recipe has
		std::vector<liquid::Area> liquids;
		liquid::AreaCells liquidCells;
		/// Its rivers, and what liquids recipes have, by the body their surfaces give
		liquid::Surfaces rivers;
		std::vector<recipe::LiquidBody> liquidBodies;
		/// Where they stand now. Null for none
		std::unique_ptr<liquid::Moves> liquidMoves;
		/// By body, one with a higher number is drawn over the others
		std::vector<int> liquidOrder;
		/// Where level liquids of different looks touch, for drawing alone: they're in liquids already
		std::vector<std::shared_ptr<const liquid::Surface>> liquidSeams;
		/// The LOD tree, the root first (gmxmap::LodNode), and its nodes' meshes. Empty for a map without one
		std::vector<gmxmap::LodNode> lodNodes;
		std::vector<gmxmap::Mesh> lodMeshes;
		/// Roads and the like, made into triangles as they're needed
		Sweeps sweeps;
		/// Trees and bushes, a square of them after another
		std::vector<gmxmap::FoliageModel> foliageModels;
		std::vector<gmxmap::FoliageCell> foliageCells;
		std::vector<gmxmap::Foliage> foliage;
		/// Its lamps. None on a map with lightmaps
		std::vector<gmxmap::Light> lights;
		std::vector<gmxmap::LightPlace> lightPlaces;
		Light light;
		/// Each hull's bounds, in its own coordinates
		std::vector<partition::Bounds> hullBounds;
		/// By MESHES record, its vertices' bounds in its tile
		std::vector<partition::Bounds> meshBounds;
		/// By LOD_MESHES record, the same
		std::vector<partition::Bounds> lodMeshBounds;
		/// A box in a mesh's tree, in its tile. With a count, that many triangles from meshBvhTriangles[first] on. Without, two
		/// boxes: the next node, and the one at first
		struct MeshBvhNode
		{
			float min[3];
			float max[3];
			std::uint32_t first;
			std::uint32_t count;
		};
		static constexpr std::uint32_t MeshBvhLeafTriangles = 8;
		/// By MESHES record, its tree's first node. NoIndex for one without triangles, or that's translucent and doesn't collide
		std::vector<std::uint32_t> meshBvhRoots;
		/// The same for its slivers, which a trace can hit outside their boxes. Few meshes have any
		std::vector<std::uint32_t> meshSliverBvhRoots;
		/// By TILES record, 1 when a colliding mesh in it has slivers
		std::vector<std::uint8_t> tileHasSlivers;
		std::vector<MeshBvhNode> meshBvhNodes;
		/// Triangles in their meshes
		std::vector<std::uint32_t> meshBvhTriangles;
		/// What its tiles, its heightmap chunks and its sweeps reach, in the world. Min past max for none.
		/// Seas aren't in it: a map's sea can reach far past its land
		partition::Bounds extent{{1e300, 1e300, 1e300}, {-1e300, -1e300, -1e300}};

		/// A MESHES or MODEL_MESHES vertex's shape
		ShapeVertex Shape(std::size_t vertex) const { return shapeVertices[vertex]; }

		/// A MESHES record's vertices whole, as VERTICES has them, and its indices. lod: a LOD_MESHES record's. No vertices
		/// when only their shapes were kept. Any thread
		void MeshGeometry(std::uint32_t mesh, bool lod, std::vector<gmxmap::Vertex>& vertices, std::vector<std::uint16_t>& meshIndices) const;

		/// The squares of foliage a box is over
		template <class Fn>
		void ForEachFoliageCell(const partition::Bounds& box, Fn&& fn) const
		{
			auto cellOf = [](double at) { return static_cast<std::int64_t>(std::floor(at / gmxmap::FoliageCellSize)); };
			auto key = [](const gmxmap::FoliageCell& cell) { return std::pair<std::int64_t, std::int64_t>(cell.index[1], cell.index[0]); };
			auto x0 = cellOf(box.min.x), x1 = cellOf(box.max.x), y1 = cellOf(box.max.y);
			for (auto y = cellOf(box.min.y); y <= y1; ++y)
			{
				auto at = std::ranges::lower_bound(foliageCells, std::pair(y, x0), {}, key);
				if (at == foliageCells.end())
					return;
				// over rows with none in reach
				if (at->index[1] > y)
				{
					y = std::min<std::int64_t>(at->index[1], y1 + 1) - 1;
					continue;
				}
				for (; at != foliageCells.end() && at->index[1] == y && at->index[0] <= x1; ++at)
					fn(*at);
			}
		}

		double TileSize() const { return world.tileSize; }
		math::Vector3d Corner(const gmxmap::Tile& tile) const;
		/// What it holds, in the world
		partition::Bounds BoundsOf(const gmxmap::Tile& tile) const;
		const gmxmap::Tile* TileAt(std::int32_t x, std::int32_t y, std::int32_t z) const;

		/// The tiles whose content may reach into the box, each once
		template <class Fn>
		void ForEachTileTouching(const partition::Bounds& box, Fn&& fn) const
		{
			if (tileCells_.empty())
				return;
			auto x0 = TileIndexOf(box.min.x), x1 = TileIndexOf(box.max.x);
			auto y0 = TileIndexOf(box.min.y), y1 = TileIndexOf(box.max.y);
			// past this many cells, walking the tiles is quicker than looking up cells
			if (static_cast<double>(x1 - x0 + 1) * static_cast<double>(y1 - y0 + 1) > static_cast<double>(tileCells_.size()))
			{
				for (std::size_t i = 0; i < tiles.size(); ++i)
				{
					if (partition::Overlaps(tileBounds_[i], box))
						fn(tiles[i]);
				}
				return;
			}
			for (auto y = y0; y <= y1; ++y)
				for (auto x = x0; x <= x1; ++x)
				{
					auto key = TileCellKey(x, y);
					auto cell = std::lower_bound(tileCells_.begin(), tileCells_.end(), key,
						[](const TileCell& c, std::uint64_t k) { return c.key < k; });
					if (cell == tileCells_.end() || cell->key != key)
						continue;
					for (auto i = cell->first; i < cell->first + cell->count; ++i)
					{
						auto index = tileCellTiles_[i];
						const auto& bounds = tileBounds_[index];
						if (!partition::Overlaps(bounds, box))
							continue;
						// a tile in several cells comes from the cell where its overlap with box starts
						if (TileIndexOf(std::max(bounds.min.x, box.min.x)) != x || TileIndexOf(std::max(bounds.min.y, box.min.y)) != y)
							continue;
						fn(tiles[index]);
					}
				}
		}

		std::int32_t TileIndexOf(double coordinate) const;

		/// The chunks whose bounds reach into the lookup cell over x and y, in HEIGHTMAP_CHUNKS' order
		std::span<const Chunk* const> ChunksAt(double x, double y) const;
		/// The chunks whose bounds reach into the box, each once
		template <class Fn>
		void ForEachChunkTouching(const partition::Bounds& box, Fn&& fn) const
		{
			auto x0 = static_cast<std::int64_t>(std::floor(box.min.x / chunkGrid_)), x1 = static_cast<std::int64_t>(std::floor(box.max.x / chunkGrid_));
			auto y0 = static_cast<std::int64_t>(std::floor(box.min.y / chunkGrid_)), y1 = static_cast<std::int64_t>(std::floor(box.max.y / chunkGrid_));
			if (static_cast<double>(x1 - x0 + 1) * static_cast<double>(y1 - y0 + 1) > static_cast<double>(chunkIndex_.size()))
			{
				for (const auto& chunk : chunks)
				{
					if (partition::Overlaps(chunk.bounds, box))
						fn(chunk);
				}
				return;
			}
			for (auto y = y0; y <= y1; ++y)
				for (auto x = x0; x <= x1; ++x)
				{
					auto found = chunkIndex_.find(Key{static_cast<std::int32_t>(x), static_cast<std::int32_t>(y), 0});
					if (found == chunkIndex_.end())
						continue;
					for (auto i = found->second.first; i < found->second.first + found->second.second; ++i)
					{
						const auto& chunk = *chunksAt_[i];
						if (!partition::Overlaps(chunk.bounds, box))
							continue;
						// a chunk in several cells comes from the cell where its overlap with box starts
						if (std::floor(std::max(chunk.bounds.min.x, box.min.x) / chunkGrid_) != static_cast<double>(x) ||
							std::floor(std::max(chunk.bounds.min.y, box.min.y) / chunkGrid_) != static_cast<double>(y))
							continue;
						fn(chunk);
					}
				}
		}
		const Heightmap& HeightmapOf(const Chunk& chunk) const { return heightmaps[chunk.record.heightmap]; }
		/// Points on a chunk's side
		std::uint32_t ChunkSide(const Chunk& chunk) const { return HeightmapOf(chunk).record.chunkCells + 1; }
		/// A chunk's point's height along its heightmap's up
		double PointHeight(const Chunk& chunk, std::uint32_t i, std::uint32_t j) const
		{
			return chunk.record.base + chunk.view.levels[0].Steps(i, j) * HeightmapOf(chunk).record.heightStep;
		}
		/// A chunk's point in the world
		math::Vector3d PointWorld(const Chunk& chunk, std::uint32_t i, std::uint32_t j) const;
		/// The cell from a chunk's point (i, j) on
		bool IsHole(const Chunk& chunk, std::uint32_t i, std::uint32_t j) const { return chunk.view.levels[0].Hole(i, j); }
		/// A point of a chunk's ground: u and v in cells from its point (0, 0), h along its heightmap's up
		struct GroundPoint
		{
			double u, v, h;
		};
		/// Calls fn(a, b, c) with each triangle of the ground of the cell from a chunk's point (i, j) on, clockwise seen
		/// from above: none in a hole
		template <class Fn>
		void ForEachCellTriangle(const Chunk& chunk, std::uint32_t i, std::uint32_t j, Fn&& fn) const
		{
			if (IsHole(chunk, i, j))
				return;
			auto at = [&](std::uint32_t a, std::uint32_t b) { return GroundPoint{double(a), double(b), PointHeight(chunk, a, b)}; };
			auto p00 = at(i, j), p10 = at(i + 1, j), p11 = at(i + 1, j + 1), p01 = at(i, j + 1);
			fn(p00, p11, p10);
			fn(p00, p01, p11);
		}
		/// A chunk's ground height along its heightmap's up at (u, v) cells from its point (0, 0). Nullopt off it and in
		/// its holes
		std::optional<double> CellHeight(const Chunk& chunk, double u, double v) const;
		/// A chunk's ground height at world x and y, met straight down. Nullopt off it, in its holes, and for a heightmap
		/// that isn't upright
		std::optional<double> ChunkHeight(const Chunk& chunk, double x, double y) const;
		/// The highest ground at x and y that's no higher than below. Nullopt off every heightmap and in their holes
		std::optional<double> GroundHeight(double x, double y, double below = 1e300) const;
		/// The ground at x and y nearest in height to z. Nullopt off every heightmap and in their holes
		std::optional<double> GroundHeightNear(double x, double y, double z) const;
		/// The liquid whose surface is nearest to z there, wherever the ground is, as it stands now. False without any
		bool LiquidAt(double x, double y, double z, liquid::Place& place) const;
		/// Of the rivers alone
		bool RiverAt(double x, double y, double z, liquid::Place& place) const;
		/// How far a body stands from where it's drawn
		double RiseOf(std::uint32_t body) const { return liquidMoves ? liquidMoves->Rise(body) : 0.0; }
		/// A level liquid's surface as it stands now, and the highest it can stand
		double SurfaceOf(const liquid::Area& area) const { return area.surface + RiseOf(area.body); }
		double HighestOf(const liquid::Area& area) const { return area.surface + (area.body < liquidBodies.size() ? liquidBodies[area.body].high : 0.0); }
		/// It's let down as far as it goes, and isn't there
		bool Gone(std::uint32_t body) const { return liquidMoves && liquidMoves->Empty(body); }
		/// A place of a river as it stands now. False when it isn't there
		bool Move(liquid::Place& place) const;
		/// How far up from where it's drawn a surface that's so much of another stands
		double RiseOf(std::uint32_t body, std::uint32_t other, double share) const
		{
			const double own = RiseOf(body);
			return other == recipe::NoLiquid ? own : own + (RiseOf(other) - own) * share;
		}
		/// Whether a point is under a heightmap that has no bottom, or inside one that has
		bool UnderGround(const math::Vector3d& point) const;

		/// Its name, or "" for none
		const std::string& MaterialName(std::uint32_t material) const;

		/// What a trace's csurface_t gives for a material
		struct SurfaceInfo
		{
			const char* name = "";
			std::int16_t props = 0;
			std::uint16_t flags = 0;
		};
		SurfaceInfo Surface(std::uint32_t material) const;

		/// Each material's surface data index from its $surfaceprop, by indexOf. Unknown ones are 0, "default"
		void ResolveSurfaces(const std::function<int(const char* name)>& indexOf);
		std::vector<std::int16_t> surfaceIndices;
		const std::string& String(std::uint32_t index) const;

		/// What the map uses in memory
		std::size_t Bytes() const;
		std::vector<std::pair<const char*, std::size_t>> BytesByPart() const;

		/// Light arriving from +x, -x, +y, -y, +z and -z, linear
		using Cube = std::array<math::Vector3f, 6>;

		/// The baked ambient light at a point, as the engine takes a leaf's ambient samples: those near it, and those of the
		/// ground lattice (gmxmap::GroundAmbientSide) over the chunks under it, weighed by the inverse square of their
		/// distance. Nullopt with none near
		std::optional<Cube> AmbientAt(const math::Vector3d& point) const;

	private:
		struct Key
		{
			std::int32_t x = 0, y = 0, z = 0;
			bool operator==(const Key&) const = default;
		};
		struct KeyHash
		{
			std::size_t operator()(const Key& key) const
			{
				auto mix = static_cast<std::uint64_t>(static_cast<std::uint32_t>(key.x)) * 0x9E3779B97F4A7C15ull;
				mix ^= static_cast<std::uint64_t>(static_cast<std::uint32_t>(key.y)) * 0xC2B2AE3D27D4EB4Full;
				mix ^= static_cast<std::uint64_t>(static_cast<std::uint32_t>(key.z)) * 0x165667B19E3779F9ull;
				return static_cast<std::size_t>(mix ^ (mix >> 29));
			}
		};

		std::unordered_map<Key, std::uint32_t, KeyHash> tileIndex_;
		/// Where each lookup cell's chunks are in chunksAt_, and how many
		std::unordered_map<Key, std::pair<std::uint32_t, std::uint32_t>, KeyHash> chunkIndex_;
		std::vector<const Chunk*> chunksAt_;
		/// World units a cell of that lookup is across: 65536, or wider for wide chunks
		double chunkGrid_ = 65536.0;
		void IndexChunks();
		/// World units an ambient lookup's grid cells are across: a lookup sees the samples in the 27 around its point
		static constexpr double AmbientGrid = 512.0;
		static Key AmbientKey(const math::Vector3d& point);

		/// An ambient sample from its AmbientGrid cell's corner, in AmbientGrid / 65536 steps
		struct AmbientSample
		{
			std::uint16_t position[3];
			std::uint16_t reserved;
			gmxmap::ColorRGBExp32 cube[6];
		};
		/// The AmbientGrid cells that have samples, by key, with where their samples start in ambientSamples_, and one past
		/// the last cell where they end
		struct AmbientCell
		{
			Key key;
			std::uint32_t first;
		};
		std::vector<AmbientSample> ambientSamples_;
		std::vector<AmbientCell> ambientCells_;
		/// Open addressing over ambientCells_ by KeyHash, NoAmbientCell where empty. A power of two long
		std::vector<std::uint32_t> ambientSlots_;
		static constexpr std::uint32_t NoAmbientCell = 0xFFFFFFFF;
		/// The cell with that key, or NoAmbientCell
		std::uint32_t FindAmbientCell(const Key& key) const;
		math::Vector3d AmbientPosition(std::uint32_t cell, const AmbientSample& sample) const;

		/// zstd frames by MESHES record then LOD_MESHES record, empty when only shapes were kept: a MESHES record's vertices
		/// past their shapes, a LOD_MESHES record's whole and then its indices. Each field's bytes are together, a byte of
		/// every vertex at a time
		std::vector<std::vector<std::byte>> packedMeshes_;

		/// By tile, BoundsOf
		std::vector<partition::Bounds> tileBounds_;
		/// The tile-sized columns of cells tiles' bounds reach into, by key: where their tiles are in tileCellTiles_ and how
		/// many
		struct TileCell
		{
			std::uint64_t key;
			std::uint32_t first;
			std::uint32_t count;
		};
		std::vector<TileCell> tileCells_;
		std::vector<std::uint32_t> tileCellTiles_;
		static std::uint64_t TileCellKey(std::int32_t x, std::int32_t y)
		{
			return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(x)) << 32) | static_cast<std::uint32_t>(y);
		}
		void IndexTiles();
	};

	/// Pitch, yaw and roll in degrees of an instance's rotation, as QuaternionAngles gives them
	math::Vector3f InstanceAngles(const gmxmap::Instance& instance);

	/// How far from its origin an instance reaches, however it's turned
	double InstanceRadius(const Level& level, const gmxmap::Instance& instance);

	/// Whether a chunk is all under a sea, deeper than depth
	bool Submerged(const Level& level, const Chunk& chunk, double depth);

	/// The GMX map loaded now, or null
	std::shared_ptr<const Level> CurrentLevel();
	void SetCurrentLevel(std::shared_ptr<const Level> level);
}
