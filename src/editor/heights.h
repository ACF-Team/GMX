#pragma once

#include "editor/object.h"
#include "editor/region.h"

#include <memory>
#include <optional>
#include <vector>

namespace gmx::editor
{
	/// How big a heightmap is in its own space, and how far apart its points are
	struct GroundSize
	{
		double sizeX = 0.0;
		double sizeY = 0.0;
		double stepX = 1.0;
		double stepY = 1.0;

		bool operator==(const GroundSize&) const = default;
	};
	/// As its object's settings have it
	GroundSize GroundSizeOf(const Object& object, const hammermesh::HeightGrid& grid);

	/// A heightmap's ground in its object's own space, with its middle at 0. Two triangles a cell, cut from its first
	/// point to its last. Only good while the heightmap is
	class Heights
	{
	public:
		/// Cells between two rows and two columns of points, up to the next tile's first
		struct Cells
		{
			std::uint32_t x = 0, y = 0;
			std::uint32_t endX = 0, endY = 0;
			Box box;
		};
		struct Hit
		{
			double along;
			math::Vector3d normal;
			std::uint32_t x, y;
			bool back;
		};

		Heights(const Heightmap& heightmap, double sizeX, double sizeY);

		bool IsSize(double x, double y) const { return x == sizeX_ && y == sizeY_; }

		math::Vector3d At(std::uint32_t x, std::uint32_t y) const;
		/// The ground's height over any place, the edge's past it
		double Over(double x, double y) const;
		/// Whether the cell from a point on is one
		bool Hole(std::uint32_t x, std::uint32_t y) const;

		/// Around all its points, holes too
		Box Bounds() const;
		std::optional<Hit> Cast(const Ray& ray) const;
		Side Against(const Region& region) const;

	private:
		const HeightTile* TileAt(const std::vector<const HeightTile*>& tiles, std::uint32_t x, std::uint32_t y) const;
		double HeightAt(std::uint32_t x, std::uint32_t y) const;
		Cells CellsOf(std::uint32_t tileX, std::uint32_t tileY) const;

		hammermesh::HeightGrid grid_{};
		std::uint32_t across_ = 0, down_ = 0;
		double sizeX_ = 0.0, sizeY_ = 0.0;
		double stepX_ = 0.0, stepY_ = 0.0;
		// a tile's values each, null for one that's flat at 0
		std::vector<const HeightTile*> heights_, holes_;
		// lowest and highest
		std::vector<std::pair<float, float>> ranges_;
	};

	/// With the size its object's settings give it. Kept for the next time
	std::shared_ptr<const Heights> HeightsOf(const Object& object, const HeightmapPtr& heightmap);
}
