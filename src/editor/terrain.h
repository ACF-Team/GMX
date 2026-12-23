#pragma once

#include "editor/heights.h"
#include "editor/object.h"

#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

/// A heightmap's layers, from the lowest up, and what they are put together
namespace gmx::editor
{
	/// Null for none
	const std::string* FindSetting(const Settings& settings, std::string_view key);
	/// In its place, or at the end
	void SetSetting(Settings& settings, std::string_view key, std::string_view value);

	enum class LayerKind
	{
		/// What's painted by hand
		Paint,
		Noise,
		/// Heights from a file
		Elevation,
		/// Only the tiles it has
		Other,
	};

	/// A layer's settings, read
	struct GroundLayer
	{
		enum Affects : unsigned
		{
			Heights = 1,
			Materials = 2,
			Holes = 4,
		};

		LayerKind kind = LayerKind::Other;
		std::string name;
		bool shown = true;
		double strength = 1.0;
		/// Else it's added to what's under it
		bool replaces = false;
		unsigned affects = Heights | Materials | Holes;
		/// The slopes it's on, in degrees
		double steepFrom = 0.0;
		double steepTo = 90.0;
		/// The material it lays
		int slot = 0;

		bool ridged = false;
		double noiseSize = 4096.0;
		double noiseHeight = 256.0;
		int noiseDetail = 5;
		std::uint32_t noiseSeed = 0;

		/// Its heights are 0 to 1 and go from low to high
		bool ranged = false;
		double low = 0.0;
		double high = 0.0;

		static GroundLayer Of(const Settings& settings);
		bool OnSlopes() const { return steepFrom > 0.0 || steepTo < 90.0; }
	};

	/// A new one's, with the default settings. id is its number in the heightmap
	Settings LayerSettings(LayerKind kind, int id);
	/// One more than the highest a layer has
	int NextLayerId(const Heightmap& heightmap);

	/// Its materials in the order of their slots, never none
	std::vector<std::string> GroundMaterials(const Object& object);
	void SetGroundMaterials(Settings& settings, std::span<const std::string> materials);

	/// Points of a heightmap, the last ones not in it
	struct PointRect
	{
		int x = 0;
		int y = 0;
		int endX = 0;
		int endY = 0;

		bool Empty() const { return x >= endX || y >= endY; }
		int Width() const { return endX - x; }
		int Height() const { return endY - y; }
		std::size_t Size() const { return Empty() ? 0 : static_cast<std::size_t>(Width()) * static_cast<std::size_t>(Height()); }
		std::size_t At(int px, int py) const { return static_cast<std::size_t>(py - y) * static_cast<std::size_t>(Width()) + static_cast<std::size_t>(px - x); }
		PointRect Grown(int by) const { return {x - by, y - by, endX + by, endY + by}; }
		PointRect Within(const PointRect& other) const;
		void Add(const PointRect& other);

		bool operator==(const PointRect&) const = default;
	};
	PointRect PointsOf(const hammermesh::HeightGrid& grid);
	PointRect PointsOfTile(const hammermesh::HeightGrid& grid, std::uint32_t tile);
	/// The tiles any of a rectangle is on, each y * tiles across + x
	std::vector<std::uint32_t> TilesOn(const hammermesh::HeightGrid& grid, const PointRect& rect);

	/// Rows of a rectangle from the tiles they're on: fn(tile, first point in the tile, where in the rectangle, how many)
	template <class Fn>
	void EachRow(const hammermesh::HeightGrid& grid, const PointRect& rect, Fn&& fn)
	{
		for (const auto tile : TilesOn(grid, rect))
		{
			const auto whole = PointsOfTile(grid, tile);
			const auto part = rect.Within(whole);
			for (int y = part.y; y < part.endY; ++y)
				fn(tile, whole.At(part.x, y), rect.At(part.x, y), static_cast<std::size_t>(part.Width()));
		}
	}

	/// Points' values, row by row
	struct GroundPatch
	{
		PointRect rect;
		std::vector<float> heights;
		/// Empty for none
		std::vector<float> holes;
		/// By slot. The first one's is always empty: it has what the others leave
		std::vector<std::vector<float>> amounts;
	};

	/// Tiles by their channel and place, each null for one that isn't there. Good while they are
	class TileIndex
	{
	public:
		TileIndex() = default;
		TileIndex(const hammermesh::HeightGrid& grid, const std::vector<HeightTilePtr>& tiles);

		bool Has(std::uint16_t channel) const { return tiles_.contains(channel); }
		const HeightTile* Find(std::uint16_t channel, std::uint32_t tile) const;
		/// 0 where there's no tile. False when there's none at all in the rectangle
		bool Read(std::uint16_t channel, const PointRect& rect, std::vector<float>& out) const;
		std::vector<std::uint16_t> Channels() const;

	private:
		hammermesh::HeightGrid grid_{};
		std::map<std::uint16_t, std::vector<const HeightTile*>> tiles_;
	};

	/// Has a layer's values while it's changed
	class LayerValues
	{
	public:
		virtual ~LayerValues() = default;
		virtual bool Has(std::uint16_t channel) const = 0;
		/// As TileIndex::Read
		virtual bool Read(std::uint16_t channel, const PointRect& rect, std::vector<float>& out) const = 0;
	};

	/// A heightmap's layers ready to be put together. Good while the heightmap is
	class GroundStack
	{
	public:
		/// keeps: noise is there again the next time a tile of it is asked for
		GroundStack(const Heightmap& heightmap, const GroundSize& size, int materials, bool keeps = true);

		/// A layer's values come from there and not its tiles
		void Use(std::size_t layer, const LayerValues& values);
		/// How many points past the ones changed in a layer look different
		int Reach() const { return reach_; }
		/// Any thread
		GroundPatch Patch(const PointRect& rect) const;

	private:
		struct Layer
		{
			GroundLayer settings;
			TileIndex tiles;
			const LayerValues* values = nullptr;
		};

		void Lay(const Layer& layer, GroundPatch& patch) const;

		hammermesh::HeightGrid grid_{};
		GroundSize size_;
		bool keeps_ = true;
		std::size_t slots_ = 1;
		int reach_ = 0;
		std::vector<Layer> layers_;
	};

	/// A noise layer's along a row of points: from x and y on, step apart, those from first on. About -1 to 1, or 0 to 1 for
	/// ridges
	void GroundNoise(const GroundLayer& layer, double x, double y, double step, int first, int count, float* out);

	/// A tile made again. Null for one with nothing in it
	struct MadeTile
	{
		std::uint32_t tile = 0;
		std::uint16_t channel = 0;
		HeightTilePtr made;
	};
	/// The ones that stay keep their places, and those that are the same are still shared
	void PutTiles(const hammermesh::HeightGrid& grid, std::vector<HeightTilePtr>& tiles, std::span<const MadeTile> made);
	/// Null for nothing but zeros
	HeightTilePtr TileOf(const hammermesh::HeightGrid& grid, std::uint32_t tile, std::uint16_t channel, std::span<const float> values);
	/// A whole tile's patch as result tiles
	void AddResult(const hammermesh::HeightGrid& grid, std::uint32_t tile, GroundPatch&& patch, std::vector<MadeTile>& out);

	/// Its result made again from its layers, on every core
	void PutTogether(Heightmap& heightmap, const GroundSize& size, int materials);
	/// Only some tiles
	void PutTogether(Heightmap& heightmap, const GroundSize& size, int materials, std::span<const std::uint32_t> tiles);
	/// An object's, with its settings. Nothing for one that isn't a heightmap
	void PutTogether(Object& object);

	/// The same with a layer more when its layers don't give all its ground, as when another program put them together:
	/// putting them together again leaves nothing out then
	HeightmapPtr WithAllLayers(const HeightmapPtr& heightmap, const GroundSize& size, int materials);
	/// Whether they're known to
	bool KnownWhole(const HeightmapPtr& heightmap);
	void KnowWhole(const HeightmapPtr& heightmap);

	/// Whether it has points to work with
	bool HasPoints(const HeightmapPtr& heightmap);
	/// Points along a side
	inline constexpr int MostGroundPoints = 16385;
	/// A flat one with a paint layer
	Object MakeGround(double sizeX, double sizeY, double spacing, std::span<const std::string> materials);
	/// More or less of it on each side, or points nearer each other. What's there stays where it is
	void ResizeGround(Object& object, double sizeX, double sizeY, double spacing);

	/// Heights 0 to 1, the top row first as in a picture
	struct HeightPicture
	{
		int width = 0;
		int height = 0;
		std::vector<std::uint16_t> values;
	};
	/// Tiles for all of a heightmap's points, 0 to 1. The picture's top is at the far end of y
	std::vector<HeightTilePtr> TilesOfPicture(const hammermesh::HeightGrid& grid, const HeightPicture& picture);
}
