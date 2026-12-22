#pragma once

// GMX maps: the on-disk layouts.
// A GMX map is a stock version 20 BSP holding a stub world and the map's entities, so a stock engine opens it. One
// entry in its game lump, id 'gmxd', is GMX's directory of 256 lumps, which hold the world.
// Little endian. World positions are doubles. Positions inside a tile are floats from the tile's corner (index times
// the tile size), inside a library model floats from the model's origin. Indices are u32, NoIndex for none

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>

namespace gmxmap
{
	inline constexpr std::uint32_t NoIndex = 0xFFFFFFFFu;

	inline constexpr std::int32_t StockIdent = 0x50534256;
	inline constexpr std::int32_t StockVersion = 20;
	inline constexpr int StockLumpCount = 64;
	inline constexpr int StockEntitiesLump = 0;
	inline constexpr int StockGameLump = 35;
	inline constexpr int StockPakfileLump = 40;

	/// The game lump entry's id, 'gmxd' as Source writes game lump ids
	inline constexpr std::int32_t DirectoryId = ('g' << 24) | ('m' << 16) | ('x' << 8) | 'd';
	inline constexpr std::uint16_t DirectoryGameLumpVersion = 1;
	/// The bytes G M X D
	inline constexpr std::uint32_t DirectoryMagic = 0x44584D47;
	inline constexpr std::uint32_t DirectoryVersion = 1;
	inline constexpr int LumpCount = 256;

	inline constexpr double DefaultTileSize = 8192.0;

	/// The entity marking a map as a GMX map. Its keys are the map's settings
	inline constexpr const char* MapEntity = "gmx_map";

	enum LumpId : int
	{
		WorldLump = 0,
		StringsLump = 1,
		TilesLump = 2,
		HeightmapChunksLump = 3,
		VerticesLump = 4,
		IndicesLump = 5,
		MeshesLump = 6,
		ModelsLump = 7,
		ModelMeshesLump = 8,
		HullsLump = 9,
		HullDataLump = 10,
		PiecesLump = 11,
		InstancesLump = 12,
		SeasLump = 13,
		LodNodesLump = 14,
		LodMeshesLump = 15,
		LodAtlasLump = 16,
		PvsLump = 17,
		BrushModelsLump = 18,
		MaterialsLump = 19,
		/// The light vrad bakes, LDR and HDR as stock keeps both
		LightmapsLump = 20,
		LightmapsHdrLump = 21,
		InstanceLightLump = 22,
		InstanceLightHdrLump = 23,
		AmbientLump = 24,
		AmbientHdrLump = 25,
		WorldLightsLump = 26,
		WorldLightsHdrLump = 27,
		HeightmapsLump = 28,
		/// What's swept along paths, made into meshes as the map is played: roads
		SweepProfilesLump = 29,
		SweepSectionsLump = 30,
		SweepPointsLump = 31,
		SweepCellsLump = 32,
		SweepsLump = 33,
		SweepRowsLump = 34,
		SweepShapesLump = 35,
		/// Each cell's shapes' vertices and indices as a block of its own, read when the cell is made
		SweepShapeDataLump = 36,
		/// MATERIALS' indices of the quad sets in SWEEP_SHAPE_DATA, each once
		SweepQuadMaterialsLump = 37,
		BuildingStylesLump = 38,
		/// Squares of buildings as boxes, for far off. Their boxes are in SWEEP_SHAPE_DATA
		BuildingFarLump = 39,
		/// What FOLIAGE is: a FoliageModel each, 256 at most
		FoliageModelsLump = 40,
		/// Squares of FOLIAGE, sorted by y then x
		FoliageCellsLump = 41,
		FoliageLump = 42,
	};

	/// The stock lump_t of version 20
	struct StockLump
	{
		std::int32_t offset;
		std::int32_t length;
		std::int32_t version;
		std::int32_t fourCC;
	};
	static_assert(sizeof(StockLump) == 16);

	struct StockHeader
	{
		std::int32_t ident;
		std::int32_t version;
		StockLump lumps[StockLumpCount];
		std::int32_t mapRevision;
	};
	static_assert(sizeof(StockHeader) == 1036);

	/// dgamelump_t
	struct GameLumpEntry
	{
		std::int32_t id;
		std::uint16_t flags;
		std::uint16_t version;
		/// From the start of the file
		std::int32_t offset;
		std::int32_t length;
	};
	static_assert(sizeof(GameLumpEntry) == 16);

	struct DirectoryEntry
	{
		/// From the start of the file
		std::uint64_t offset;
		/// In the file
		std::uint64_t length;
		/// Decompressed
		std::uint64_t fullLength;
		std::uint32_t version;
		std::uint32_t flags;
	};
	static_assert(sizeof(DirectoryEntry) == 32);

	/// DirectoryEntry::flags
	inline constexpr std::uint32_t LumpCompressed = 1u << 0;
	/// With LumpCompressed: the data cut into chunks, each its own LZMA stream, so they decompress apart. A ChunkedHeader,
	/// each chunk's length in the file as a uint64_t, then the chunks
	inline constexpr std::uint32_t LumpChunked = 1u << 1;
	/// With LumpChunked: each chunk is a Zstandard frame instead
	inline constexpr std::uint32_t LumpZstd = 1u << 2;

	struct ChunkedHeader
	{
		/// Decompressed, the last one's shorter
		std::uint64_t chunkLength;
		std::uint64_t chunkCount;
	};
	static_assert(sizeof(ChunkedHeader) == 16);

	/// How long the chunks Attach and Rewrite write are, decompressed
	inline constexpr std::uint64_t ChunkLength = 16ull << 20;

	struct Directory
	{
		std::uint32_t magic;
		std::uint32_t version;
		std::uint32_t lumpCount;
		std::uint32_t reserved;
		DirectoryEntry lumps[LumpCount];
	};
	static_assert(sizeof(Directory) == 16 + 32 * LumpCount);

	struct World
	{
		double tileSize;
		/// The lowest and highest tile index on x, y and z that holds anything
		std::int32_t tileMin[3];
		std::int32_t tileMax[3];
		std::uint32_t tileCount;
		std::uint32_t heightmapCount;
		std::uint32_t chunkCount;
		std::uint32_t seaCount;
		/// LightingMode
		std::uint32_t lighting;
		/// WorldGeneration
		std::uint32_t worldGeneration;
		/// LightCompression
		std::uint32_t lightCompression;
		std::uint32_t reserved;
	};
	static_assert(sizeof(World) == 64);

	enum LightingMode : std::uint32_t
	{
		/// Light baked by vrad into the lighting lumps
		Lightmapped = 0,
		/// Lit live, the sun with its shadows and the sky: of the lighting lumps only WORLDLIGHTS has anything, those two,
		/// from gmxbsp
		Realtime = 1,
	};

	enum WorldGeneration : std::uint32_t
	{
		/// vbsp's brushwork and gmx_map's keys, through gmxbsp
		VbspGeneration = 0,
	};

	enum LightCompression : std::uint32_t
	{
		/// The lighting lumps LZMA compressed, exact
		LzmaLight = 0,
	};

	/// TILES, sorted by z, then y, then x
	struct Tile
	{
		/// Its corner is index times the tile size
		std::int32_t index[3];
		std::uint32_t flags;
		std::uint32_t meshFirst, meshCount;
		std::uint32_t instanceFirst, instanceCount;
		std::uint32_t pieceFirst, pieceCount;
		/// The LOD tree's leaf for it
		std::uint32_t lodNode;
		/// What it holds, from its corner. Can stick out past the tile
		float boundsMin[3];
		float boundsMax[3];
		std::uint32_t reserved[3];
	};
	static_assert(sizeof(Tile) == 80);

	/// Tile::flags
	inline constexpr std::uint32_t TileSolid = 1u << 0;

	/// HEIGHTMAPS: the records, then their material slots. A heightmap is a grid of heights over a rectangle that can sit
	/// anywhere and turn any way, cut into square chunks. Where heightmaps overlapped in the editor the compiler has
	/// already cut the hidden ground out as holes and blended the borders, so each one is drawn and collided as it is.
	/// They're in the editor's order, lowest first: where two overlap, the later one is on top
	struct Heightmap
	{
		/// Point (0, 0) in the world
		double origin[3];
		/// Its x, y and up, unit length. Point (i, j) at height h is origin + x * i * spacing[0] + y * j * spacing[1] + up * h
		double axes[3][3];
		/// Units between points along x and along y
		double spacing[2];
		/// Units a stored height step is
		double heightStep;
		/// How far under its surface it's solid to traces, 0 for as far as the game's default
		double depth;
		/// World units per texel of its materials
		double texelSize;
		std::uint32_t pointsX, pointsY;
		/// Cells on a chunk's side, a power of two. A chunk has chunkCells + 1 points a side, the last row and column
		/// shared with the next chunk's
		std::uint32_t chunkCells;
		std::uint32_t chunksX, chunksY;
		/// HEIGHTMAP_CHUNKS: chunksX * chunksY of them, rows from y 0
		std::uint32_t chunkFirst;
		/// From the start of the lump: slotCount u32 MATERIALS, the materials its chunks' slots name
		std::uint32_t slotOffset, slotCount;
		/// Coarser copies each chunk has after its own: chunkCells / 2 cells a side, then / 4, ...
		std::uint32_t lodCount;
		std::uint32_t flags;
	};
	static_assert(sizeof(Heightmap) == 176);

	/// Heightmap::flags
	/// Holes cut collision too, not only drawing
	inline constexpr std::uint32_t HeightmapHolesCollide = 1u << 0;

	/// The step a compiler stores heights in unless told otherwise
	inline constexpr double DefaultHeightStep = 1.0 / 16.0;

	/// HEIGHTMAP_CHUNKS: the records, then their data
	struct HeightmapChunk
	{
		/// The height a stored 0 is, along its heightmap's up
		double base;
		/// Its lowest and highest height, from base
		float heightMin, heightMax;
		/// HEIGHTMAPS
		std::uint32_t heightmap;
		/// Its place in its heightmap's chunks
		std::uint16_t x, y;
		/// Bits a stored height has, 0 to 32. 0 is flat at base
		std::uint8_t bits;
		/// Material slots it uses
		std::uint8_t slotCount;
		std::uint16_t flags;
		std::uint32_t reserved;
		/// From the start of the lump. slotCount u8 slots of its heightmap's, the first having what the others leave,
		/// then each level, its own points then each coarser copy's, n points a side: n * n heights of bits bits from
		/// the lowest bit up, then (slotCount - 1) * n * n u8 amounts of the slots after the first, a slot after
		/// another, then with ChunkHoles a bit each of the (n - 1) * (n - 1) cells, a cell being from its point on to
		/// the next on x and y. Points and cells go in rows from y 0, and each part starts on 4 bytes.
		std::uint64_t dataOffset;
		std::uint64_t dataLength;
	};
	static_assert(sizeof(HeightmapChunk) == 48);

	/// HeightmapChunk::flags
	inline constexpr std::uint16_t ChunkHoles = 1u << 0;
	/// Every cell is a hole: nothing to draw or collide with
	inline constexpr std::uint16_t ChunkEmpty = 1u << 1;
	struct Vertex
	{
		float position[3];
		/// 10 bits each for x, y and z, -1 to 1 (PackNormal)
		std::uint32_t normal;
		/// In texels: divided by the material's size when drawn
		float uv[2];
		/// Its place in its mesh's lightmap chart, in luxels: luxel k's centre is at k + 0.5
		float luxel[2];
		/// 0xAARRGGBB
		std::uint32_t colour;
		/// 0xAARRGGBB: a four-way blend material's weights, as the engine's vertex specular
		std::uint32_t blend;
	};
	static_assert(sizeof(Vertex) == 40);

	/// MESHES, MODEL_MESHES and LOD_MESHES. Triangles are wound clockwise seen from the front, as Source's are
	struct Mesh
	{
		/// MATERIALS
		std::uint32_t material;
		std::uint32_t vertexFirst, vertexCount;
		/// Triangle lists, relative to vertexFirst
		std::uint32_t indexFirst, indexCount;
		/// Its lightmap chart's size in luxels, 0 for none. Its faces' lightmaps sit apart in it, a luxel between them
		std::uint16_t chartWidth, chartHeight;
		/// World units per luxel, its finest face's
		float luxelSize;
		std::uint32_t flags;
	};
	static_assert(sizeof(Mesh) == 32);

	/// Mesh::flags
	inline constexpr std::uint32_t MeshLightmapped = 1u << 0;
	inline constexpr std::uint32_t MeshFourWayBlend = 1u << 1;
	inline constexpr std::uint32_t MeshTranslucent = 1u << 2;
	inline constexpr std::uint32_t MeshNoShadow = 1u << 3;
	/// Collides as a triangle soup: ground that isn't heightfield, roads
	inline constexpr std::uint32_t MeshCollides = 1u << 4;
	/// Its vertices' colours are baked into its lightmap by vrad, and it's drawn with a white material: far LOD meshes, a
	/// material's average colour each
	inline constexpr std::uint32_t MeshColourInLight = 1u << 5;

	enum ModelKind : std::uint32_t
	{
		/// A game .mdl, drawn and collided as the engine does it
		StudioModel = 0,
		/// Meshes and hulls in the file
		EmbeddedModel = 1,
	};

	struct Model
	{
		std::uint32_t kind;
		/// STRINGS: the .mdl's path, or a name
		std::uint32_t name;
		/// MODEL_MESHES
		std::uint32_t meshFirst, meshCount;
		/// HULLS
		std::uint32_t hullFirst, hullCount;
		float boundsMin[3];
		float boundsMax[3];
		/// MODEL_MESHES: simpler versions of itself
		std::uint32_t lodFirst, lodCount;
		std::uint32_t reserved[2];
	};
	static_assert(sizeof(Model) == 64);

	struct Hull
	{
		/// HULL_DATA's vertices and planes
		std::uint32_t vertexFirst, vertexCount;
		std::uint32_t planeFirst, planeCount;
		/// CONTENTS_ flags
		std::uint32_t contents;
		/// MATERIALS: what it's made of, for physics
		std::uint32_t material;
	};
	static_assert(sizeof(Hull) == 24);

	/// A hull's side, pointing out: normal . p = distance on it. Includes the bevels a box needs to slide along it
	struct HullPlane
	{
		float normal[3];
		float distance;
		/// MATERIALS
		std::uint32_t material;
	};
	static_assert(sizeof(HullPlane) == 20);

	/// HULL_DATA: u32 vertexCount, float vertices[vertexCount][3], u32 planeCount, HullPlane planes[planeCount]
	struct HullVertex
	{
		float position[3];
	};
	static_assert(sizeof(HullVertex) == 12);

	/// A convex piece of the world: a brush
	struct Piece
	{
		/// HULLS, from its tile's corner
		std::uint32_t hull;
		/// MESHES: its own drawn faces, or none when they're in the tile's meshes
		std::uint32_t faceMesh;
	};
	static_assert(sizeof(Piece) == 8);

	struct Instance
	{
		double origin[3];
		/// x, y, z, w
		float rotation[4];
		float scale;
		/// MODELS
		std::uint32_t model;
		std::uint32_t skin;
		std::uint32_t flags;
		/// 0 for none
		float fadeMin, fadeMax;
	};
	static_assert(sizeof(Instance) == 64);

	/// Instance::flags
	inline constexpr std::uint32_t InstanceSolid = 1u << 0;
	inline constexpr std::uint32_t InstanceCastsShadows = 1u << 1;
	inline constexpr std::uint32_t InstanceNoLodMerge = 1u << 2;
	/// prop_static's disablevertexlighting: vrad bakes it no light, and it's lit from the ambient light where it stands
	inline constexpr std::uint32_t InstanceNoVertexLight = 1u << 3;

	/// A sea: water from bottom to surface over a rectangle, where nothing solid is
	struct Sea
	{
		double surface;
		double bottom;
		double areaMin[2];
		double areaMax[2];
		/// MATERIALS
		std::uint32_t surfaceMaterial;
		std::uint32_t undersideMaterial;
		/// CONTENTS_WATER or CONTENTS_SLIME
		std::uint32_t contents;
		std::uint32_t reserved;
	};
	static_assert(sizeof(Sea) == 64);

	/// LOD_NODES: the root first, over every tile, and each node's children together. A tile is a level 0 node, drawn
	/// with its own meshes. A node above is its children's meshes simplified, with lightmaps of their own, or has no meshes
	/// when that saves too little, and its children are drawn
	struct LodNode
	{
		/// 0 is one tile, n is 2^n tiles on a side
		std::uint32_t level;
		/// In 2^level tiles
		std::int32_t index[3];
		/// LOD_NODES. None for a tile's
		std::uint32_t firstChild, childCount;
		/// LOD_MESHES, from the node's corner. Their vertices and indices are in VERTICES and INDICES, after the tiles'
		std::uint32_t meshFirst, meshCount;
		/// LOD_ATLAS, or none
		std::uint32_t atlas;
		/// Past this from the eye, it's drawn instead of its children
		float switchDistance;
		/// The most its surface is from the full detail one
		float error;
		float reserved;
	};
	static_assert(sizeof(LodNode) == 48);

	/// What a material is made of and how it draws
	struct Material
	{
		/// STRINGS
		std::uint32_t name;
		/// STRINGS: its $surfaceprop, or none for "default"
		std::uint32_t surfaceProp;
		std::uint32_t flags;
		/// Its texture's average colour, linear
		float reflectivity[3];
		/// SURF_ flags, as a trace's surface gives them
		std::uint32_t surfaceFlags;
		std::uint32_t reserved;
	};
	static_assert(sizeof(Material) == 32);

	/// Light as stock lightmaps hold it: r, g and b times 2^exponent, over 255
	struct ColorRGBExp32
	{
		std::uint8_t r, g, b;
		std::int8_t exponent;
	};
	static_assert(sizeof(ColorRGBExp32) == 4);

	/// A light style that isn't there
	inline constexpr std::uint8_t NoStyle = 255;

	/// LIGHTMAPS and LIGHTMAPS_HDR: this, then an entry per heightmap chunk (HEIGHTMAP_CHUNKS' order), then one per MESHES
	/// record and one per LOD_MESHES record after them, then the luxels. A chunk's lightmap is width luxels a side
	/// spread evenly over it, one on each edge, in rows from its y 0, its edges the same luxels as its neighbours'. vrad
	/// picks each chunk's luxel count: coarse on bare ground, fine where something shades it. A mesh's is its chart
	struct LightmapsHeader
	{
		std::uint32_t chunkCount;
		std::uint32_t meshCount;
	};
	static_assert(sizeof(LightmapsHeader) == 8);

	struct LightmapEntry
	{
		/// From the start of the lump, NoOffset for no light. Per style, a map, or four with LightmapBumped (the flat one,
		/// then the three bump directions as the engine orders them), each width * height luxels
		std::uint64_t dataOffset;
		std::uint16_t width, height;
		/// As a face's: up to four, the first 0 for the normal light, NoStyle past the last
		std::uint8_t styles[4];
		std::uint32_t flags;
		std::uint32_t reserved;
	};
	static_assert(sizeof(LightmapEntry) == 24);

	inline constexpr std::uint64_t NoOffset = ~0ull;

	/// LightmapEntry::flags
	inline constexpr std::uint32_t LightmapBumped = 1u << 0;

	/// INSTANCE_LIGHT and INSTANCE_LIGHT_HDR: an instance count, an entry per instance, then the colours. A studio model's
	/// vertices are its .vvd's, each body part's models' in order, which every LOD draws a share of. An embedded model's
	/// are its MODEL_MESHES' vertices, then its LODs'
	struct InstanceLightEntry
	{
		/// From the start of the lump, NoOffset for none
		std::uint64_t dataOffset;
		std::uint32_t vertexCount;
		std::uint32_t reserved;
	};
	static_assert(sizeof(InstanceLightEntry) == 16);

	/// AMBIENT and AMBIENT_HDR: a cell count, the cells sorted by z, then y, then x, then the samples. A cell is a tile's
	/// space, whether the map has a tile there or not. Models are lit from the samples around them, as from the engine's
	/// leaf ambient samples
	struct AmbientCell
	{
		/// Its corner is index times the tile size
		std::int32_t index[3];
		std::uint32_t sampleFirst, sampleCount;
	};
	static_assert(sizeof(AmbientCell) == 20);

	struct AmbientSample
	{
		/// From its cell's corner, in tileSize / 65536 steps
		std::uint16_t position[3];
		std::uint16_t reserved;
		/// Light arriving from +x, -x, +y, -y, +z and -z
		ColorRGBExp32 cube[6];
	};
	static_assert(sizeof(AmbientSample) == 32);

	/// vrad's ambient samples over the ground: GroundAmbientSide x GroundAmbientSide over each heightmap chunk, evenly
	/// spaced and half a step in from its edges, at each of these heights along its up
	inline constexpr double GroundAmbientHeights[2] = {48.0, 256.0};
	inline constexpr int GroundAmbientSide = 2;

	/// WORLD_LIGHTS and WORLD_LIGHTS_HDR: the lights the engine lights models with, as stock dworldlight_t
	struct WorldLight
	{
		double origin[3];
		float intensity[3];
		/// The way a spot or the sun points
		float normal[3];
		/// emittype_t
		std::int32_t type;
		std::int32_t style;
		float stopdot, stopdot2, exponent, radius;
		float constantAttn, linearAttn, quadraticAttn;
		std::uint32_t flags;
	};
	static_assert(sizeof(WorldLight) == 88);

	/// Sweeps: cross-sections swept along paths, which the game makes into meshes for the cells near what needs them
	/// (gmxsweep.h) instead of the map holding the meshes. They're drawn, traced and collided with as MESHES are, and lit by
	/// the ground's light under them. A profile is a run of sections, each a line of points across the path

	/// SWEEP_PROFILES
	struct SweepProfile
	{
		/// SWEEP_SECTIONS
		std::uint32_t sectionFirst, sectionCount;
	};
	static_assert(sizeof(SweepProfile) == 8);

	/// SWEEP_SECTIONS
	struct SweepSection
	{
		/// MATERIALS, or none for its sweep's own
		std::uint32_t material;
		/// SWEEP_POINTS, two at least. Its faces are between each point and the next
		std::uint32_t pointFirst, pointCount;
		std::uint32_t flags;
	};
	static_assert(sizeof(SweepSection) == 16);

	/// SweepSection::flags
	/// The last point joins back to the first
	inline constexpr std::uint32_t SectionClosed = 1u << 0;

	/// SWEEP_POINTS: a section's point in the plane across the path, x along a row's right and y along its up
	struct SweepPoint
	{
		float x, y;
	};
	static_assert(sizeof(SweepPoint) == 8);

	/// World units a sweep cell is across
	inline constexpr double SweepCellSize = 16384.0;

	/// SWEEP_CELLS, sorted by y, then x: the square of the world index times SweepCellSize is the corner of, with the sweeps
	/// and shapes that start in it
	struct SweepCell
	{
		std::int32_t index[2];
		/// The height its rows and shapes are from
		double base;
		/// SWEEPS
		std::uint32_t sweepFirst, sweepCount;
		/// SWEEP_SHAPES
		std::uint32_t shapeFirst, shapeCount;
		/// What it holds, from its corner at base. Can stick out past the cell
		float boundsMin[3];
		float boundsMax[3];
		/// SWEEP_SHAPE_DATA: where its block starts, how long it is there and unpacked. A Zstandard frame of a
		/// SweepShapeBlock, its shapes' vertices, their indices, its quad sets, then their quads
		std::uint64_t shapeData;
		std::uint32_t shapeDataLength, shapeDataFull;
	};
	static_assert(sizeof(SweepCell) == 72);

	/// SWEEPS
	struct Sweep
	{
		/// SWEEP_PROFILES
		std::uint32_t profile;
		/// MATERIALS: its own, for sections without one
		std::uint32_t material;
		/// SWEEP_ROWS, two at least
		std::uint32_t rowFirst, rowCount;
		std::uint32_t flags;
		/// World units per texel across and along, and the texels added, as a brush face's
		float scale[2];
		float shift[2];
		/// The widest it is across, for how far off it still shows
		float width;
	};
	static_assert(sizeof(Sweep) == 40);

	/// Sweep::flags and SweepShape::flags
	inline constexpr std::uint32_t SweepCollides = 1u << 0;

	/// SWEEP_ROWS: a step along a sweep's path. A section's point (x, y) is at position + (right * x + up * y) * radius
	struct SweepRow
	{
		/// From its cell's corner at its base
		float position[3];
		/// Unit length times 32767
		std::int16_t right[3];
		std::int16_t up[3];
		float radius;
		/// World units along the path, for the texture. Starts under 4096 texels, whole runs of 4096 taken off
		float along;
	};
	static_assert(sizeof(SweepRow) == 32);

	/// SWEEP_SHAPES: triangles that go with the sweeps, as where roads meet. Clockwise seen from the front
	struct SweepShape
	{
		/// MATERIALS
		std::uint32_t material;
		/// Its cell's block's vertices
		std::uint32_t vertexFirst, vertexCount;
		/// Its cell's block's indices: u16, relative to its first vertex
		std::uint32_t indexFirst, indexCount;
		std::uint32_t flags;
	};
	static_assert(sizeof(SweepShape) == 24);

	/// What a cell's block of SWEEP_SHAPE_DATA starts with
	struct SweepShapeBlock
	{
		std::uint32_t vertexCount, indexCount;
		std::uint32_t quadSetCount, quadCount;
		/// Its Buildings and their BuildingPoints, after the quads
		std::uint32_t buildingCount, buildingPointCount;
	};
	static_assert(sizeof(SweepShapeBlock) == 24);

	/// Flat quads on one plane, as a sign's letters are: drawn, never solid. They face the way right crossed with up does
	struct SweepQuadSet
	{
		/// From its cell's corner at its base
		float origin[3];
		/// Unit vectors along the plane: to the right and up, seen from the front
		float right[3];
		float up[3];
		/// MATERIALS
		std::uint32_t material;
		/// Its cell's block's quads
		std::uint32_t quadFirst, quadCount;
	};
	static_assert(sizeof(SweepQuadSet) == 48);

	struct SweepQuad
	{
		/// From its set's origin along right and up, in SweepQuadStep units
		std::int16_t left, right, top, bottom;
		/// The texels at its left top and right bottom, in sixteenths
		std::uint16_t u0, v0, u1, v1;
	};
	static_assert(sizeof(SweepQuad) == 16);
	inline constexpr float SweepQuadStep = 1.0f / 32.0f;

	enum BuildingRoof : std::uint8_t
	{
		RoofFlat = 0,
		/// Two slopes, along the building
		RoofGabled = 1,
		/// Four
		RoofHipped = 2,
	};

	/// A building, which the game makes from its outline (gmxbuilding.h). Heights are from its cell's base
	struct Building
	{
		/// The lowest ground at its walls, its floor and the top of its walls
		float ground, floor, eave;
		/// BUILDING_STYLES
		std::uint16_t style;
		std::uint8_t roof;
		std::uint8_t pointCount;
		/// Its cell's block's building points, anticlockwise seen from above
		std::uint32_t pointFirst;
		/// What its colour and windows are picked by
		std::uint32_t seed;
	};
	static_assert(sizeof(Building) == 24);

	struct BuildingPoint
	{
		/// From its cell's corner
		std::int16_t x, y;
	};
	static_assert(sizeof(BuildingPoint) == 4);

	inline constexpr std::uint32_t BuildingTints = 8;
	/// A pitched roof rises this far at most, a big one is flat on top
	inline constexpr float BuildingMostRoof = 260.0f;

	/// BUILDING_STYLES
	struct BuildingStyle
	{
		/// MATERIALS: the walls', the ground floor's or none, a flat roof's and a pitched one's, and a plain white one for
		/// far off. A wall's texture has a window a bay across and a storey down, and is plain at its top left corner
		std::uint32_t wall, ground, roofFlat, roofPitched, flat;
		/// World units
		float storeyHeight, bayWidth, parapet, overhang;
		/// A pitched roof's rise over its run
		float pitch;
		/// World units per texel
		float roofScale;
		/// Texels a bay and a storey are, and the bays across a texture
		float wallTexels[2], groundTexels[2];
		std::int32_t wallTiles, groundTiles;
		/// 0xAARRGGBB, one a building
		std::uint32_t tints[BuildingTints];
		std::uint32_t tintCount;
		/// The walls' and roofs' mean colour, 0xAARRGGBB, linear
		std::uint32_t wallColour, flatColour, pitchedColour;
	};
	static_assert(sizeof(BuildingStyle) == 116);

	/// BUILDING_FAR: a square of level level, SweepCellSize * BuildingFarCells * 2^level across. A level has the ones of the
	/// level under it, the small ones a quarter as many and twice as wide
	struct BuildingFar
	{
		std::int32_t index[2];
		std::uint32_t level;
		std::uint32_t count;
		/// The height its boxes are from
		double base;
		/// SWEEP_SHAPE_DATA: a Zstandard frame of its BuildingBoxes
		std::uint64_t data;
		std::uint32_t dataLength, reserved;
		/// How far up and down from base they reach
		float low, high;
	};
	static_assert(sizeof(BuildingFar) == 48);
	inline constexpr int BuildingFarCells = 4;

	/// FOLIAGE_MODELS
	struct FoliageModel
	{
		/// MODELS
		std::uint32_t model;
		/// InstanceSolid and InstanceCastsShadows
		std::uint32_t flags;
	};
	static_assert(sizeof(FoliageModel) == 8);

	inline constexpr double FoliageCellSize = 16384.0;

	/// The world material foliage with the model material is drawn with, under materials/
	inline std::string FoliageMaterial(const std::string& map, const std::string& material)
	{
		return "maps/" + map + "/foliage/" + material;
	}

	/// FOLIAGE_CELLS: a square's plants
	struct FoliageCell
	{
		/// Its corner is index times FoliageCellSize
		std::int32_t index[2];
		/// FOLIAGE
		std::uint32_t first, count;
		/// A plant's height is low and its z times step
		float low, step;
	};
	static_assert(sizeof(FoliageCell) == 24);

	/// FOLIAGE: a tree, a bush or a lamp post
	struct Foliage
	{
		/// In units from its cell's corner, and steps up
		std::uint64_t x : 14, y : 14, z : 14;
		/// Its yaw in 128ths of a turn
		std::uint64_t turn : 7;
		/// FoliageScale
		std::uint64_t size : 7;
		/// FOLIAGE_MODELS
		std::uint64_t model : 8;
	};
	static_assert(sizeof(Foliage) == 8);
	inline constexpr std::uint32_t FoliagePlaces = 1u << 14, FoliageTurns = 128, FoliageSizes = 128;
	static_assert(FoliagePlaces == FoliageCellSize);

	/// 1 is one of them, for what's drawn as it was made
	inline constexpr float FoliageLeastScale = 0.25f, FoliageScaleStep = 1.0f / 64.0f;
	inline constexpr float FoliageMostScale = FoliageLeastScale + FoliageScaleStep * (FoliageSizes - 1);

	inline float FoliageScale(const Foliage& plant)
	{
		return FoliageLeastScale + static_cast<float>(plant.size) * FoliageScaleStep;
	}

	inline float FoliageYaw(const Foliage& plant)
	{
		return static_cast<float>(plant.turn) * (360.0f / FoliageTurns);
	}

	inline void FoliageOrigin(const FoliageCell& cell, const Foliage& plant, double (&origin)[3])
	{
		origin[0] = cell.index[0] * FoliageCellSize + static_cast<double>(plant.x) + 0.5;
		origin[1] = cell.index[1] * FoliageCellSize + static_cast<double>(plant.y) + 0.5;
		origin[2] = static_cast<double>(cell.low) + static_cast<double>(plant.z) * static_cast<double>(cell.step);
	}

	struct BuildingBox
	{
		/// Its middle, in 65536ths of the square from its corner
		std::uint16_t x, y;
		/// Its bottom from the square's base, and how high it is
		std::int16_t bottom;
		std::uint16_t height;
		/// Half its sides, and the way the long one goes in 256ths of a half turn
		std::uint16_t halfLong, halfShort;
		std::uint8_t turn;
		/// A pitched roof's rise, in 4 units
		std::uint8_t rise;
		std::uint16_t reserved;
		/// 0xAARRGGBB
		std::uint32_t wall, roof;
	};
	static_assert(sizeof(BuildingBox) == 24);

	struct SweepShapeVertex
	{
		/// From its cell's corner at its base
		float position[3];
		/// PackNormal
		std::uint32_t normal;
		/// In texels
		float uv[2];
	};
	static_assert(sizeof(SweepShapeVertex) == 24);

	/// Material::flags
	inline constexpr std::uint32_t MaterialTranslucent = 1u << 0;
	inline constexpr std::uint32_t MaterialFourWayBlend = 1u << 1;
	inline constexpr std::uint32_t MaterialWater = 1u << 2;
	inline constexpr std::uint32_t MaterialNoDraw = 1u << 3;
	inline constexpr std::uint32_t MaterialBumped = 1u << 4;

	// CONTENTS_ flags
	inline constexpr std::uint32_t ContentsSolid = 0x1;
	inline constexpr std::uint32_t ContentsWindow = 0x2;
	inline constexpr std::uint32_t ContentsGrate = 0x8;
	inline constexpr std::uint32_t ContentsSlime = 0x10;
	inline constexpr std::uint32_t ContentsWater = 0x20;
	inline constexpr std::uint32_t ContentsMoveable = 0x4000;
	inline constexpr std::uint32_t ContentsPlayerClip = 0x10000;
	inline constexpr std::uint32_t ContentsMonsterClip = 0x20000;
	inline constexpr std::uint32_t ContentsDetail = 0x8000000;
	inline constexpr std::uint32_t ContentsLadder = 0x20000000;

	/// A unit normal as Vertex::normal holds it
	inline std::uint32_t PackNormal(float x, float y, float z)
	{
		auto field = [](float v) {
			if (v < -1.0f)
				v = -1.0f;
			if (v > 1.0f)
				v = 1.0f;
			return static_cast<std::uint32_t>(static_cast<int>((v * 0.5f + 0.5f) * 1023.0f + 0.5f)) & 0x3FFu;
		};
		return field(x) | (field(y) << 10) | (field(z) << 20);
	}

	inline void UnpackNormal(std::uint32_t packed, float& x, float& y, float& z)
	{
		auto value = [](std::uint32_t bits) { return static_cast<float>(bits & 0x3FFu) / 1023.0f * 2.0f - 1.0f; };
		x = value(packed);
		y = value(packed >> 10);
		z = value(packed >> 20);
	}
}
