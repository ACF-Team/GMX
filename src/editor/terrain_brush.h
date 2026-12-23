#pragma once

#include "editor/sculpt.h"
#include "editor/terrain.h"

#include <cstdint>
#include <map>
#include <memory>
#include <vector>

/// Brushes on a heightmap's paint layer
namespace gmx::editor
{
	enum class GroundTool
	{
		Raise,
		Smooth,
		Flatten,
		Ramp,
		Erode,
		Paint,
		Holes,
	};

	struct GroundBrush
	{
		GroundTool tool = GroundTool::Raise;
		/// In the heightmap's own units
		double radius = 512.0;
		double strength = 0.5;
		Falloff falloff = Falloff::Smooth;
		/// Lowers, sharpens, erases and the like
		bool turned = false;
		/// Smooths what the tool is for
		bool smooths = false;
		/// The material it paints
		int slot = 0;

		bool operator==(const GroundBrush&) const = default;
	};

	/// How many cells the compiled map's chunks have along a side
	int GroundChunkCells(const GroundSize& size);
	/// Materials a chunk can show
	inline constexpr int MostChunkMaterials = 4;

	/// Something painted on one layer of a heightmap, which stays as it was
	class GroundStroke
	{
	public:
		GroundStroke(HeightmapPtr heightmap, const GroundSize& size, int materials, std::size_t layer, const GroundBrush& brush);
		~GroundStroke();
		GroundStroke(const GroundStroke&) = delete;
		GroundStroke& operator=(const GroundStroke&) = delete;

		/// The brush goes there from where it was, in the heightmap's own space. size and strength are how much of its own it has
		void To(double x, double y, double size = 1.0, double strength = 1.0);
		/// Straight from one height to another
		void Ramp(const math::Vector3d& from, const math::Vector3d& to);

		/// As it is so far. Only what changed since the last time is made again
		HeightmapPtr Now();
		/// As putting all its layers together gives it
		HeightmapPtr Done();

	private:
		struct Work;
		class Values;

		Work& At(std::uint32_t tile) { return *work_[tile]; }
		void Ready(const PointRect& rect);
		void Dirty(const PointRect& rect);
		void Refresh();
		void KeepToFew();
		void Dab(double x, double y);
		void DabMaterial(double x, double y);
		void DabHoles(double x, double y);
		void SmoothMaterial(double x, double y);
		void Gather(const PointRect& rect, std::vector<float>& out);
		void Scatter(const PointRect& rect, const std::vector<float>& from);
		PointRect Round(double x, double y, double radius) const;
		/// 0 in the middle, 1 at the brush's edge
		double From(double x, double y, int px, int py) const;
		std::vector<HeightTilePtr>& LayerTiles(Heightmap& heightmap) const { return heightmap.layers[layer_].tiles; }

		const HeightmapPtr was_;
		const hammermesh::HeightGrid grid_;
		const GroundSize size_;
		const std::size_t slots_;
		const std::size_t layer_;
		/// As it is in the dab being made
		GroundBrush brush_;
		const double radius_;
		const double strength_;
		/// What a change of the layer's heights shows as
		double shows_ = 1.0;
		TileIndex before_;
		GroundStack stackBefore_;
		GroundStack stack_;
		std::unique_ptr<Values> values_;
		std::vector<std::unique_ptr<Work>> work_;
		std::vector<std::uint32_t> ready_;
		HeightmapPtr now_;
		bool started_ = false;
		double x_ = 0.0;
		double y_ = 0.0;
		double sizeAt_ = 1.0;
		double strengthAt_ = 1.0;
		/// Of the way to the next dab
		double left_ = 0.0;
		double level_ = 0.0;
		std::uint32_t dabs_ = 0;
	};
}
