#pragma once

#include <array>
#include <cstdint>
#include <expected>
#include <memory>
#include <span>
#include <string>
#include <vector>

// gmx_map's heightmap ground and its blend map, as GMXH and GMXW files hold them (gmx/world/heightmap_ground.h), in
// blocks that copies share until one of them changes. A copy is an undo step or what the preview draws

namespace gmx::hammer
{
	class TerrainGrid
	{
	public:
		struct Region
		{
			std::uint32_t minI = 0, minJ = 0, maxI = 0, maxJ = 0;

			bool Empty() const { return minI > maxI || minJ > maxJ; }
		};

		/// Samples of height steps across and up, spacing apart from originX and originY, all at height
		static TerrainGrid Flat(std::uint32_t columns, std::uint32_t rows, double spacing, double originX, double originY, double scale,
			std::int16_t height);

		static std::expected<TerrainGrid, std::string> FromHeightFile(std::span<const std::uint8_t> bytes);
		/// The blend map has to be on the same samples
		std::expected<void, std::string> LoadBlendFile(std::span<const std::uint8_t> bytes);
		/// Every sample all the first texture
		void AddBlend();

		std::vector<std::uint8_t> HeightFile() const;
		std::vector<std::uint8_t> BlendFile() const;

		std::uint32_t Columns() const { return columns_; }
		std::uint32_t Rows() const { return rows_; }
		double Spacing() const { return spacing_; }
		double OriginX() const { return originX_; }
		double OriginY() const { return originY_; }
		/// Units a height step is
		double Scale() const { return scale_; }
		bool HasBlend() const { return !blend_.empty(); }

		std::int16_t Height(std::uint32_t i, std::uint32_t j) const;
		void SetHeight(std::uint32_t i, std::uint32_t j, std::int16_t steps);
		std::array<std::uint8_t, 4> Blend(std::uint32_t i, std::uint32_t j) const;
		void SetBlend(std::uint32_t i, std::uint32_t j, const std::array<std::uint8_t, 4>& weights);

		/// Between the samples around a point in whole steps, as gmxbsp compiles the ground, in units
		double HeightAt(double x, double y) const;
		/// Between the samples around a point, the edge's past them
		std::array<std::uint8_t, 4> BlendAt(double x, double y) const;
		std::int16_t LowestStep() const;
		std::int16_t HighestStep() const;

		/// The samples that differ from another copy of the same grid, by block
		Region ChangedFrom(const TerrainGrid& other) const;

	private:
		static constexpr std::uint32_t BlockSize = 64;

		template <class T>
		using Blocks = std::vector<std::shared_ptr<std::vector<T>>>;

		std::size_t BlockOf(std::uint32_t i, std::uint32_t j) const { return (j / BlockSize) * blocksAcross_ + i / BlockSize; }
		static std::size_t InBlock(std::uint32_t i, std::uint32_t j) { return (j % BlockSize) * BlockSize + i % BlockSize; }

		template <class T>
		static std::vector<T>& Unique(Blocks<T>& blocks, std::size_t block);

		std::uint32_t columns_ = 0;
		std::uint32_t rows_ = 0;
		std::uint32_t blocksAcross_ = 0;
		double spacing_ = 1.0;
		double originX_ = 0.0;
		double originY_ = 0.0;
		double scale_ = 1.0;
		Blocks<std::int16_t> heights_;
		Blocks<std::array<std::uint8_t, 4>> blend_;
	};
}
