#include "hammer/terrain_grid.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>
#include <limits>

namespace gmx::hammer
{
	namespace
	{
		constexpr std::uint32_t HeightMagic = 0x48584d47; // "GMXH"
		constexpr std::uint32_t BlendMagic = 0x57584d47; // "GMXW"
		constexpr std::size_t HeightHeader = 48;
		constexpr std::size_t BlendHeader = 40;

		template <class T>
		T Read(std::span<const std::uint8_t> bytes, std::size_t at)
		{
			T value;
			std::memcpy(&value, bytes.data() + at, sizeof(T));
			return value;
		}

		template <class T>
		void Put(std::vector<std::uint8_t>& bytes, const T& value)
		{
			auto at = bytes.size();
			bytes.resize(at + sizeof(T));
			std::memcpy(bytes.data() + at, &value, sizeof(T));
		}
	}

	template <class T>
	std::vector<T>& TerrainGrid::Unique(Blocks<T>& blocks, std::size_t block)
	{
		auto& shared = blocks[block];
		if (shared.use_count() > 1)
			shared = std::make_shared<std::vector<T>>(*shared);
		return *shared;
	}

	TerrainGrid TerrainGrid::Flat(std::uint32_t columns, std::uint32_t rows, double spacing, double originX, double originY, double scale,
		std::int16_t height)
	{
		TerrainGrid grid;
		grid.columns_ = columns;
		grid.rows_ = rows;
		grid.spacing_ = spacing;
		grid.originX_ = originX;
		grid.originY_ = originY;
		grid.scale_ = scale;
		grid.blocksAcross_ = (columns + BlockSize - 1) / BlockSize;
		std::uint32_t blocksUp = (rows + BlockSize - 1) / BlockSize;
		for (std::size_t b = 0; b < std::size_t(grid.blocksAcross_) * blocksUp; ++b)
			grid.heights_.push_back(std::make_shared<std::vector<std::int16_t>>(BlockSize * BlockSize, height));
		return grid;
	}

	std::expected<TerrainGrid, std::string> TerrainGrid::FromHeightFile(std::span<const std::uint8_t> bytes)
	{
		if (bytes.size() < HeightHeader || Read<std::uint32_t>(bytes, 0) != HeightMagic || Read<std::uint32_t>(bytes, 4) != 1)
			return std::unexpected("it isn't a version 1 GMXH heightmap");
		auto columns = Read<std::uint32_t>(bytes, 8);
		auto rows = Read<std::uint32_t>(bytes, 12);
		auto spacing = Read<double>(bytes, 16);
		std::size_t samples = std::size_t(columns) * rows;
		if (columns < 2 || rows < 2 || !(spacing > 0.0) || bytes.size() != HeightHeader + samples * 2)
			return std::unexpected("its size doesn't match its header");
		auto grid = Flat(columns, rows, spacing, Read<double>(bytes, 24), Read<double>(bytes, 32), Read<double>(bytes, 40), 0);
		for (std::uint32_t j = 0; j < rows; ++j)
		{
			for (std::uint32_t i = 0; i < columns; ++i)
				grid.SetHeight(i, j, Read<std::int16_t>(bytes, HeightHeader + (std::size_t(j) * columns + i) * 2));
		}
		return grid;
	}

	std::expected<void, std::string> TerrainGrid::LoadBlendFile(std::span<const std::uint8_t> bytes)
	{
		if (bytes.size() < BlendHeader || Read<std::uint32_t>(bytes, 0) != BlendMagic || Read<std::uint32_t>(bytes, 4) != 1)
			return std::unexpected("it isn't a version 1 GMXW blend map");
		auto columns = Read<std::uint32_t>(bytes, 8);
		auto rows = Read<std::uint32_t>(bytes, 12);
		if (columns != columns_ || rows != rows_ || Read<double>(bytes, 16) != spacing_ || Read<double>(bytes, 24) != originX_ ||
			Read<double>(bytes, 32) != originY_)
			return std::unexpected("its samples aren't the heightmap's");
		if (bytes.size() != BlendHeader + std::size_t(columns) * rows * 4)
			return std::unexpected("its size doesn't match its header");
		AddBlend();
		for (std::uint32_t j = 0; j < rows; ++j)
		{
			for (std::uint32_t i = 0; i < columns; ++i)
			{
				std::array<std::uint8_t, 4> weights;
				std::memcpy(weights.data(), bytes.data() + BlendHeader + (std::size_t(j) * columns + i) * 4, 4);
				SetBlend(i, j, weights);
			}
		}
		return {};
	}

	void TerrainGrid::AddBlend()
	{
		blend_.clear();
		for (std::size_t b = 0; b < heights_.size(); ++b)
			blend_.push_back(std::make_shared<std::vector<std::array<std::uint8_t, 4>>>(BlockSize * BlockSize, std::array<std::uint8_t, 4>{255, 0, 0, 0}));
	}

	std::vector<std::uint8_t> TerrainGrid::HeightFile() const
	{
		std::vector<std::uint8_t> bytes;
		bytes.reserve(HeightHeader + std::size_t(columns_) * rows_ * 2);
		Put(bytes, HeightMagic);
		Put(bytes, std::uint32_t{1});
		Put(bytes, columns_);
		Put(bytes, rows_);
		Put(bytes, spacing_);
		Put(bytes, originX_);
		Put(bytes, originY_);
		Put(bytes, scale_);
		for (std::uint32_t j = 0; j < rows_; ++j)
		{
			for (std::uint32_t i = 0; i < columns_; ++i)
				Put(bytes, Height(i, j));
		}
		return bytes;
	}

	std::vector<std::uint8_t> TerrainGrid::BlendFile() const
	{
		std::vector<std::uint8_t> bytes;
		if (!HasBlend())
			return bytes;
		bytes.reserve(BlendHeader + std::size_t(columns_) * rows_ * 4);
		Put(bytes, BlendMagic);
		Put(bytes, std::uint32_t{1});
		Put(bytes, columns_);
		Put(bytes, rows_);
		Put(bytes, spacing_);
		Put(bytes, originX_);
		Put(bytes, originY_);
		for (std::uint32_t j = 0; j < rows_; ++j)
		{
			for (std::uint32_t i = 0; i < columns_; ++i)
				Put(bytes, Blend(i, j));
		}
		return bytes;
	}

	std::int16_t TerrainGrid::Height(std::uint32_t i, std::uint32_t j) const
	{
		return (*heights_[BlockOf(i, j)])[InBlock(i, j)];
	}

	void TerrainGrid::SetHeight(std::uint32_t i, std::uint32_t j, std::int16_t steps)
	{
		Unique(heights_, BlockOf(i, j))[InBlock(i, j)] = steps;
	}

	std::array<std::uint8_t, 4> TerrainGrid::Blend(std::uint32_t i, std::uint32_t j) const
	{
		if (!HasBlend())
			return {255, 0, 0, 0};
		return (*blend_[BlockOf(i, j)])[InBlock(i, j)];
	}

	void TerrainGrid::SetBlend(std::uint32_t i, std::uint32_t j, const std::array<std::uint8_t, 4>& weights)
	{
		if (HasBlend())
			Unique(blend_, BlockOf(i, j))[InBlock(i, j)] = weights;
	}

	double TerrainGrid::HeightAt(double x, double y) const
	{
		double fx = std::clamp((x - originX_) / spacing_, 0.0, double(columns_ - 1));
		double fy = std::clamp((y - originY_) / spacing_, 0.0, double(rows_ - 1));
		auto i = std::min(std::uint32_t(fx), columns_ - 1), j = std::min(std::uint32_t(fy), rows_ - 1);
		auto i1 = std::min(i + 1, columns_ - 1), j1 = std::min(j + 1, rows_ - 1);
		double tx = fx - i, ty = fy - j;
		double bottom = Height(i, j) + (Height(i1, j) - Height(i, j)) * tx;
		double top = Height(i, j1) + (Height(i1, j1) - Height(i, j1)) * tx;
		double steps = bottom + (top - bottom) * ty;
		return double(std::lround(std::clamp(steps, -32768.0, 32767.0))) * scale_;
	}

	std::array<std::uint8_t, 4> TerrainGrid::BlendAt(double x, double y) const
	{
		double fx = std::clamp((x - originX_) / spacing_, 0.0, double(columns_ - 1));
		double fy = std::clamp((y - originY_) / spacing_, 0.0, double(rows_ - 1));
		auto i = std::min(std::uint32_t(fx), columns_ - 1), j = std::min(std::uint32_t(fy), rows_ - 1);
		auto i1 = std::min(i + 1, columns_ - 1), j1 = std::min(j + 1, rows_ - 1);
		double tx = fx - i, ty = fy - j;
		auto a = Blend(i, j), b = Blend(i1, j), c = Blend(i, j1), d = Blend(i1, j1);
		std::array<std::uint8_t, 4> out{};
		for (int k = 0; k < 4; ++k)
		{
			double bottom = a[k] + (b[k] - a[k]) * tx;
			double top = c[k] + (d[k] - c[k]) * tx;
			out[k] = std::uint8_t(std::clamp(std::lround(bottom + (top - bottom) * ty), 0l, 255l));
		}
		return out;
	}

	std::int16_t TerrainGrid::LowestStep() const
	{
		std::int16_t low = std::numeric_limits<std::int16_t>::max();
		for (std::uint32_t j = 0; j < rows_; ++j)
			for (std::uint32_t i = 0; i < columns_; ++i)
				low = std::min(low, Height(i, j));
		return low;
	}

	std::int16_t TerrainGrid::HighestStep() const
	{
		std::int16_t high = std::numeric_limits<std::int16_t>::min();
		for (std::uint32_t j = 0; j < rows_; ++j)
			for (std::uint32_t i = 0; i < columns_; ++i)
				high = std::max(high, Height(i, j));
		return high;
	}

	TerrainGrid::Region TerrainGrid::ChangedFrom(const TerrainGrid& other) const
	{
		Region region{UINT32_MAX, UINT32_MAX, 0, 0};
		bool sameShape = other.columns_ == columns_ && other.rows_ == rows_ && other.heights_.size() == heights_.size() &&
			other.HasBlend() == HasBlend();
		for (std::size_t b = 0; b < heights_.size(); ++b)
		{
			bool changed = !sameShape || heights_[b] != other.heights_[b] || (HasBlend() && blend_[b] != other.blend_[b]);
			if (!changed)
				continue;
			auto bi = std::uint32_t(b % blocksAcross_) * BlockSize, bj = std::uint32_t(b / blocksAcross_) * BlockSize;
			region.minI = std::min(region.minI, bi);
			region.minJ = std::min(region.minJ, bj);
			region.maxI = std::max(region.maxI, std::min(bi + BlockSize - 1, columns_ - 1));
			region.maxJ = std::max(region.maxJ, std::min(bj + BlockSize - 1, rows_ - 1));
		}
		return region;
	}
}
