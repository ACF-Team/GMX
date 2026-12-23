#pragma once

#include "gmx/level/recipes.h"
#include "gmx/math/vector.h"
#include "gmx/partition/spatial_grid.h"

#include "gmxsweep.h"

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

// A GMX map's sweeps (gmxmap.h): roads and the like, held as paths and cross-sections and made into triangles a cell at
// a time as something needs them, the least recently used let go past a budget. Drawing, traces and collision all take
// a cell's triangles from here

namespace gmx::level
{
	/// A sweep cell's triangles, from its corner
	struct BuiltSweeps
	{
		math::Vector3d corner;
		std::vector<gmxsweep::Vertex> vertices;
		std::vector<gmxsweep::Part> parts;
		/// A part's triangles in runs of TrianglesPerRun, each run's box from the corner
		struct Run
		{
			float min[3];
			float max[3];
		};
		static constexpr std::uint32_t TrianglesPerRun = 32;
		/// By part
		std::vector<std::vector<Run>> runs;

		std::size_t Bytes() const;
	};

	class Sweeps
	{
	public:
		/// Takes the lumps' records. False with why when they don't fit each other or the map's materials
		bool Load(gmxsweep::Data data, std::size_t materialCount, std::string& error);

		bool Empty() const { return data_.Empty(); }
		const gmxsweep::Data& Data() const { return data_; }
		std::size_t CellCount() const { return data_.cells.size(); }
		/// What a cell holds, in the world
		const partition::Bounds& BoundsOf(std::uint32_t cell) const { return bounds_[cell]; }
		math::Vector3d CornerOf(std::uint32_t cell) const;
		/// What they all hold. Min past max for none
		const partition::Bounds& Extent() const { return extent_; }

		/// The cells whose content reaches into the box, each once
		template <class Fn>
		void ForEachCellTouching(const partition::Bounds& box, Fn&& fn) const
		{
			if (data_.cells.empty() || !partition::Overlaps(extent_, box))
				return;
			auto index = [](double coordinate) { return static_cast<std::int64_t>(std::floor(coordinate / gmxmap::SweepCellSize)); };
			auto x0 = index(box.min.x - overhang_), x1 = index(box.max.x + overhang_);
			auto y0 = index(box.min.y - overhang_), y1 = index(box.max.y + overhang_);
			// past this many squares, walking the cells is quicker than looking them up
			if (static_cast<double>(x1 - x0 + 1) * static_cast<double>(y1 - y0 + 1) > static_cast<double>(data_.cells.size()))
			{
				for (std::uint32_t cell = 0; cell < data_.cells.size(); ++cell)
				{
					if (partition::Overlaps(bounds_[cell], box))
						fn(cell);
				}
				return;
			}
			for (auto y = y0; y <= y1; ++y)
				for (auto x = x0; x <= x1; ++x)
				{
					auto found = index_.find(Key(static_cast<std::int32_t>(x), static_cast<std::int32_t>(y)));
					if (found != index_.end() && partition::Overlaps(bounds_[found->second], box))
						fn(found->second);
				}
		}

		/// A cell's triangles, made now when they aren't held. Any thread
		std::shared_ptr<const BuiltSweeps> Built(std::uint32_t cell) const;

		/// A cell's triangles with what recipes make of it as it is a little way off. Not held. Any thread
		BuiltSweeps Plain(std::uint32_t cell) const;

		/// Cells as they're drawn far off (gmxsweep::BuildFar), from corner. withRecipes: what recipes make of them too. Not
		/// held. Any thread
		BuiltSweeps Far(const std::vector<std::uint32_t>& cells, const gmxsweep::FarDetail& detail, bool withRecipes, const math::Vector3d& corner) const;

		/// The materials a cell's sweeps and shapes are drawn with, each with whether any of it collides. Recipes' aren't in it
		std::vector<std::pair<std::uint32_t, bool>> MaterialsOf(std::uint32_t cell) const;

		/// Cells made since the map loaded
		std::uint64_t Made() const;
		/// What the records and the held cells use in memory
		std::size_t Bytes() const;

		/// What recipes make in the same squares
		Recipes recipes;

	private:
		void AddRecipes(std::uint32_t cell, recipe::Detail detail, gmxsweep::Cell& made) const;

		static std::uint64_t Key(std::int32_t x, std::int32_t y)
		{
			return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(x)) << 32) | static_cast<std::uint32_t>(y);
		}

		/// Bytes of built cells held before the least recently used are let go
		static constexpr std::size_t Budget = 192ull << 20;

		gmxsweep::Data data_;
		std::size_t materialCount_ = 0;
		std::vector<partition::Bounds> bounds_;
		partition::Bounds extent_{{1e300, 1e300, 1e300}, {-1e300, -1e300, -1e300}};
		/// How far past its square a cell's content reaches at most
		double overhang_ = 0.0;
		std::unordered_map<std::uint64_t, std::uint32_t> index_;

		struct Held
		{
			std::shared_ptr<const BuiltSweeps> built;
			std::uint64_t used = 0;
		};
		mutable std::mutex mutex_;
		mutable std::unordered_map<std::uint32_t, Held> held_;
		mutable std::size_t heldBytes_ = 0;
		mutable std::uint64_t clock_ = 0;
		mutable std::uint64_t made_ = 0;
	};

	struct Level;

	/// The ground whose light a point takes: the heightmap chunk under it, and the point in the chunk's cells from its
	/// point (0, 0), inside the chunk
	struct GroundLightPoint
	{
		/// HEIGHTMAP_CHUNKS, or gmxmap::NoIndex with no ground there
		std::uint32_t chunk = gmxmap::NoIndex;
		double u = 0.0;
		double v = 0.0;
	};

	/// The topmost ground at a point's x and y that isn't a hole there, else any ground there. hint: a chunk to try first
	GroundLightPoint GroundLightAt(const Level& level, const math::Vector3d& point, std::uint32_t hint = gmxmap::NoIndex);
	/// The same point in a given chunk's cells, held inside it
	GroundLightPoint GroundLightIn(const Level& level, std::uint32_t chunk, const math::Vector3d& point);
}
