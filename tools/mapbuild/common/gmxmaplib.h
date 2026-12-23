#pragma once

// GMX maps in memory (gmxmap.h): finding the GMX directory in a stock BSP, reading its lumps, and putting GMX lumps
// into a stock BSP that vbsp wrote, or into a GMX map in place of its own

#include "gmxmap.h"

#include <array>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace gmxmap
{
	using Bytes = std::vector<std::uint8_t>;

	struct Lump
	{
		Bytes data;
		std::uint32_t version = 1;
		/// Written as Zstandard chunks (LumpChunked, LumpZstd) where that's smaller
		bool compress = false;
		/// The map isn't whole without it (LumpNeeded)
		bool needed = false;
	};

	struct Map
	{
		/// The stock entity lump, its text without the closing zero
		std::string entities;
		std::array<Lump, LumpCount> lumps;
	};

	/// Whether the file is a stock BSP with a GMX directory. size can be just the start of the file, up to the end of
	/// the game lump's entry list: false when it's too short to tell
	bool HasDirectory(const std::uint8_t* data, std::size_t size);

	/// False for a map that needs a lump this doesn't know, with which
	bool KnowsAll(const Directory& directory, std::string* error);

	/// Where the game lump's entries end, for reading just enough of a file for HasDirectory. 0 when it isn't a BSP
	std::size_t DirectoryProbeSize(const std::uint8_t* header, std::size_t size);

	/// skip: lumps left empty, unread
	bool Load(const std::uint8_t* data, std::size_t size, Map& map, std::string* error, const std::array<bool, LumpCount>* skip = nullptr);

	/// A lump as the file stores it, packed or not
	struct StoredLump
	{
		int lump = 0;
		DirectoryEntry entry{};
		Bytes data;
	};

	/// One lump of a GMX map's file as it's stored, to be read later with Unpack. Empty data for a lump the map doesn't have
	bool StoredLumpOf(const std::uint8_t* data, std::size_t size, int lump, StoredLump& out, std::string* error);

	/// A stored lump's data, as Load reads it
	bool Unpack(const StoredLump& stored, Bytes& out, std::string* error);

	/// stock with the lumps added: its game lump gets the directory, and the GMX lumps' data goes last, after the pakfile:
	/// the stock lumps' offsets are 32-bit, the directory's aren't. Empty lumps aren't written
	bool Attach(const Bytes& stock, const std::array<Lump, LumpCount>& lumps, Bytes& out, std::string* error);

	/// Attach straight to a file, letting go of each lump once it's written
	bool AttachToFile(const Bytes& stock, std::array<Lump, LumpCount>& lumps, const char* path, std::uint64_t& size, std::string* error);

	/// How hard Attach and Rewrite pack lumps: Zstandard's levels
	inline int PackLevel = 12;

	/// A GMX map with all its lumps replaced by lumps, as Attach writes them
	bool Rewrite(const Bytes& map, const std::array<Lump, LumpCount>& lumps, Bytes& out, std::string* error);

	/// Records as a lump's bytes and back
	template <class T>
	Bytes BytesOf(const std::vector<T>& records)
	{
		Bytes bytes(records.size() * sizeof(T));
		if (!bytes.empty())
			std::memcpy(bytes.data(), records.data(), bytes.size());
		return bytes;
	}

	template <class T>
	std::vector<T> RecordsOf(const Bytes& bytes)
	{
		std::vector<T> records(bytes.size() / sizeof(T));
		if (!records.empty())
			std::memcpy(records.data(), bytes.data(), records.size() * sizeof(T));
		return records;
	}

	/// STRINGS, each string once
	class StringTable
	{
	public:
		std::uint32_t Add(const std::string& text);
		std::size_t Count() const { return strings_.size(); }
		Bytes Write() const;

	private:
		std::vector<std::string> strings_;
		std::unordered_map<std::string, std::uint32_t> indices_;
	};

	/// STRINGS read back. False when it's malformed
	bool ReadStrings(const Bytes& lump, std::vector<std::string>& strings, std::string* error);

	/// HULL_DATA as written
	struct HullData
	{
		std::vector<HullVertex> vertices;
		std::vector<HullPlane> planes;
	};

	Bytes WriteHullData(const HullData& data);
	bool ReadHullData(const Bytes& lump, HullData& data, std::string* error);

	/// One level of a heightmap chunk's data, to write
	struct ChunkLevel
	{
		/// Points a side
		std::uint32_t side = 0;
		/// side * side stored steps
		std::vector<std::uint32_t> steps;
		/// side * side per slot after the first
		std::vector<std::uint8_t> amounts;
		/// (side - 1) * (side - 1) cells, non-zero a hole. Empty for none
		std::vector<std::uint8_t> holes;
	};

	/// The bytes of a chunk's data: its slots, then its levels. Every level has the same holes or none
	Bytes EncodeChunk(const std::vector<std::uint8_t>& slots, int bits, const std::vector<ChunkLevel>& levels);

	/// One level of a heightmap chunk's data, read where it lies
	struct ChunkLevelView
	{
		std::uint32_t side = 0;
		int bits = 0;
		int slotCount = 0;
		const std::uint8_t* heights = nullptr;
		/// The slots after the first, side * side each
		const std::uint8_t* amounts = nullptr;
		/// Null for none
		const std::uint8_t* holes = nullptr;
		const std::uint8_t* end = nullptr;

		std::uint32_t Steps(std::uint32_t i, std::uint32_t j) const;
		/// How much of slot k at a point, 0 to 255
		std::uint8_t Amount(int k, std::uint32_t i, std::uint32_t j) const;
		/// The cell from point (i, j) on
		bool Hole(std::uint32_t i, std::uint32_t j) const;
	};

	struct ChunkView
	{
		const std::uint8_t* slots = nullptr;
		int slotCount = 0;
		/// Its own points, then its coarser copies
		std::vector<ChunkLevelView> levels;
	};

	/// A chunk's data in lump, which has to outlive the view
	bool ViewChunk(const Bytes& lump, const Heightmap& heightmap, const HeightmapChunk& chunk, ChunkView& view, std::string* error);
	/// The fewest bits that hold steps from 0 to highest
	int BitsFor(std::uint32_t highest);

	/// How many cells a side a heightmap's chunks have: about a tile of the map, 32 to 128. A mesh holds no more
	std::uint32_t ChunkCellsFor(double spacing, double tileSize);

	/// How many slots a heightmap draws blended at once, as Lightmapped_4WayBlend has textures
	inline constexpr int BlendSlots = 4;
	/// The Lightmapped_4WayBlend material the compiler makes for drawing some of a heightmap's slots, each after the one
	/// before: maps/<map>/heightmap<h>_<slot>_<slot>... from the lowest slot up
	std::string BlendMaterialName(std::string_view map, std::uint32_t heightmap, const int* slots, int count);

	/// One chunk's or mesh's light in LIGHTMAPS
	struct Lightmap
	{
		std::uint16_t width = 0;
		std::uint16_t height = 0;
		std::array<std::uint8_t, 4> styles{NoStyle, NoStyle, NoStyle, NoStyle};
		bool bumped = false;
		/// Per style, per map, width * height. Empty for no light
		std::vector<ColorRGBExp32> luxels;

		int StyleCount() const;
		int MapCount() const { return bumped ? 4 : 1; }
	};

	struct Lightmaps
	{
		std::vector<Lightmap> chunks;
		std::vector<Lightmap> meshes;
	};

	Bytes WriteLightmaps(const Lightmaps& lightmaps);
	bool ReadLightmaps(const Bytes& lump, Lightmaps& lightmaps, std::string* error);

	/// INSTANCE_LIGHT: by instance, a colour per vertex, empty for none
	using InstanceLight = std::vector<std::vector<ColorRGBExp32>>;

	Bytes WriteInstanceLight(const InstanceLight& light);
	bool ReadInstanceLight(const Bytes& lump, InstanceLight& light, std::string* error);

	struct Ambient
	{
		std::vector<AmbientCell> cells;
		std::vector<AmbientSample> samples;
	};

	Bytes WriteAmbient(const Ambient& ambient);
	bool ReadAmbient(const Bytes& lump, Ambient& ambient, std::string* error);

}
