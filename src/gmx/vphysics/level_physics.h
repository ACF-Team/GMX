#pragma once

#include "gmx/level/cell_grid.h"
#include "gmx/math/vector.h"
#include "gmx/partition/spatial_grid.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace gmx::level
{
	struct Level;
}

// A GMX map's world (level/level.h) in this process's physics environment, each object's collision made the first time
// it's placed: its pieces as convex hulls, one static object per tile, contents and surface, its colliding meshes as a
// triangle soup per tile and surface, and its heightfield as a triangle soup per column, every few samples where it's deep
// under a sea. Each object is made at its tile's corner, so its shapes are small floats.
// Its solid instances are static objects of their models' first collision solid (the .phy's), as the engine makes a
// static prop's, and traces meet them through vphysics as they meet stock static props.
// A sea is static boxes from its bottom to its surface, a stock map's extent across at most, over the parts of its rectangle
// where the ground dips under it and around what the map has. Each is a fluid as vbsp writes a water volume's (surfaceprop
// water, damping 0.01, the sea's contents), floating what's in it.
// Both sides have those around players (a client its own) and awake objects, by 4,096-unit cells: within 4 cells made a
// few a tick or frame, past 6 let go without waking what lies on them. Before each step, what an awake object can reach in
// it (its radius, twice what its speed carries it, and a margin) is made at once if it isn't yet, so nothing moves where
// the map's objects aren't. The soups are made on worker threads (collide_maker.h), unless one's needed at once.
// Collision let go is kept, about a million triangles of it, the longest let go freed first. With
// -gmx_all_collision a server has all of them, and a client those within 65,536 units of its player on either axis, made and
// let go a few a frame as it moves on, and its moving objects out of that reach sleep. A sea stays once it's made. Both are
// in world space (client_world.h)

namespace gmx::vphysics
{
	inline constexpr std::string_view AllCollisionOption = "-gmx_all_collision";

	/// Main thread, once a frame: the server's environment, its players where they are in the world
	void UpdateLevelPhysics(std::span<const math::Vector3d> players);
	/// The client's: where its player is in the world, when it's in a game
	void UpdateClientLevelPhysics(const std::optional<math::Vector3d>& player = std::nullopt);
	void UpdateLevelPhysics(bool client, const std::optional<math::Vector3d>& player, std::span<const math::Vector3d> players);
	/// Where the client keeps its environment, which the server's isn't
	void SetClientEnvironment(void* const* global);
	/// How many workers make collision, whatever the launch option says. Only while neither side has a GMX map
	void SetCollisionWorkers(std::size_t workers);

	/// The current map's models' collision, loaded once per map for the whole process
	class InstanceShapes
	{
	public:
		InstanceShapes() = default;
		~InstanceShapes();
		InstanceShapes(const InstanceShapes&) = delete;
		InstanceShapes& operator=(const InstanceShapes&) = delete;

		/// The model's first solid, null when it has none
		const void* Collide(std::uint32_t model) const { return model < models_.size() ? models_[model].collide : nullptr; }
		/// Its surface data index
		int Surface(std::uint32_t model) const { return model < models_.size() ? models_[model].surface : 0; }

		/// A solid instance with collision, and the sphere it reaches in however it's turned
		struct Solid
		{
			double origin[3];
			float radius;
			/// MODELS
			std::uint32_t model;
			/// Pitch, yaw and roll in degrees
			math::Vector3f angles;
		};

		/// Each solid instance or solid plant whose sphere's box overlaps box, once
		template <class Fn>
		void ForEachSolidNear(const partition::Bounds& box, Fn&& fn) const
		{
			if (cells_.empty() || !partition::Overlaps(solidBounds_, box))
				return;
			auto x0 = CellOf(box.min.x), x1 = CellOf(box.max.x);
			auto y0 = CellOf(box.min.y), y1 = CellOf(box.max.y);
			auto visit = [&](std::int64_t x, std::int64_t y, const Cell& cell) {
				if (cell.zMax < box.min.z || cell.zMin > box.max.z)
					return;
				for (auto i = cell.first; i < cell.first + cell.count; ++i)
				{
					const auto& solid = solids_[cellSolids_[i]];
					double r = solid.radius;
					if (solid.origin[0] - r > box.max.x || solid.origin[0] + r < box.min.x || solid.origin[1] - r > box.max.y ||
						solid.origin[1] + r < box.min.y || solid.origin[2] - r > box.max.z || solid.origin[2] + r < box.min.z)
						continue;
					// a sphere in several cells comes from the cell where its overlap with box starts
					if (CellOf(std::max(solid.origin[0] - r, box.min.x)) != x || CellOf(std::max(solid.origin[1] - r, box.min.y)) != y)
						continue;
					fn(solid);
				}
			};
			// past this many cells, walking the ones there are is quicker
			if (static_cast<double>(x1 - x0 + 1) * static_cast<double>(y1 - y0 + 1) > static_cast<double>(cells_.size()))
			{
				for (const auto& cell : cells_)
				{
					auto x = static_cast<std::int64_t>(static_cast<std::int32_t>(cell.key >> 32));
					auto y = static_cast<std::int64_t>(static_cast<std::int32_t>(cell.key & 0xffffffffu));
					if (x >= x0 && x <= x1 && y >= y0 && y <= y1)
						visit(x, y, cell);
				}
				return;
			}
			for (auto y = y0; y <= y1; ++y)
				for (auto x = x0; x <= x1; ++x)
				{
					if (const auto* cell = cellGrid_.Find(cells_, x, y))
						visit(x, y, *cell);
				}
		}

		/// Each solid instance or solid plant whose cell and sphere box can be reached along the swept box before getLimit()
		template <class LimitFn, class Fn>
		void ForEachSolidAlong(const math::Vector3d& start, const math::Vector3d& delta, const math::Vector3d& extents,
			LimitFn&& getLimit, Fn&& fn) const
		{
			if (cells_.empty())
				return;
			for (std::size_t axis = 0; axis < 3; ++axis)
			{
				if (!std::isfinite(start[axis]) || !std::isfinite(delta[axis]) || !std::isfinite(extents[axis]))
					return;
			}
			auto sweepBox = [&](const double bmin[3], const double bmax[3], double pad, double limit, double& enter, double& leave) {
				enter = 0.0;
				leave = limit;
				for (std::size_t axis = 0; axis < 3; ++axis)
				{
					double reach = extents[axis] + pad;
					double low = bmin[axis] - reach;
					double high = bmax[axis] + reach;
					double d = delta[axis];
					if (std::abs(d) < 1e-12)
					{
						if (start[axis] < low || start[axis] > high)
							return false;
						continue;
					}
					double t0 = (low - start[axis]) / d;
					double t1 = (high - start[axis]) / d;
					if (!std::isfinite(t0) || !std::isfinite(t1))
						continue;
					if (t0 > t1)
						std::swap(t0, t1);
					enter = std::max(enter, t0);
					leave = std::min(leave, t1);
					if (enter > leave)
						return false;
				}
				return true;
			};

			const double allMin[3] = {solidBounds_.min.x, solidBounds_.min.y, solidBounds_.min.z};
			const double allMax[3] = {solidBounds_.max.x, solidBounds_.max.y, solidBounds_.max.z};
			double enter = 0.0, leave = 0.0;
			if (!sweepBox(allMin, allMax, 1.0, getLimit(), enter, leave))
				return;

			auto part = delta * (leave - enter);
			double length = std::hypot(part.x, part.y, part.z);
			double pieceLen = std::max({CellSize, 1.0, 2.0 * std::abs(extents.x), 2.0 * std::abs(extents.y), 2.0 * std::abs(extents.z)});
			int pieces = static_cast<int>(std::clamp(std::ceil(length / pieceLen), 1.0, 4096.0));
			auto end = start + delta;
			partition::Bounds swept{
				{std::min(start.x, end.x) - extents.x, std::min(start.y, end.y) - extents.y, std::min(start.z, end.z) - extents.z},
				{std::max(start.x, end.x) + extents.x, std::max(start.y, end.y) + extents.y, std::max(start.z, end.z) + extents.z}};

			for (int k = 0; k < pieces; ++k)
			{
				double from = enter + (leave - enter) * k / pieces;
				double to = enter + (leave - enter) * (k + 1) / pieces;
				double limit = getLimit();
				if (limit < from)
					break;
				auto a = start + delta * from;
				auto b = start + delta * to;
				partition::Bounds region;
				for (std::size_t axis = 0; axis < 3; ++axis)
				{
					region.min[axis] = std::max(std::min(a[axis], b[axis]) - extents[axis] - 1.0, swept.min[axis]);
					region.max[axis] = std::min(std::max(a[axis], b[axis]) + extents[axis] + 1.0, swept.max[axis]);
				}
				auto x0 = CellOf(region.min.x), x1 = CellOf(region.max.x);
				auto y0 = CellOf(region.min.y), y1 = CellOf(region.max.y);
				auto visit = [&](std::int64_t x, std::int64_t y, const Cell& cell) {
					const double cmin[3] = {x * CellSize, y * CellSize, cell.zMin};
					const double cmax[3] = {(x + 1) * CellSize, (y + 1) * CellSize, cell.zMax};
					double ce = 0.0, cl = 0.0;
					if (!sweepBox(cmin, cmax, 1.0, getLimit(), ce, cl))
						return;
					for (auto i = cell.first; i < cell.first + cell.count; ++i)
					{
						const auto& solid = solids_[cellSolids_[i]];
						double r = solid.radius;
						if (solid.origin[0] - r > region.max.x || solid.origin[0] + r < region.min.x || solid.origin[1] - r > region.max.y ||
							solid.origin[1] + r < region.min.y || solid.origin[2] - r > region.max.z || solid.origin[2] + r < region.min.z)
							continue;
						if (CellOf(std::max(solid.origin[0] - r, region.min.x)) != x || CellOf(std::max(solid.origin[1] - r, region.min.y)) != y)
							continue;
						fn(solid);
					}
				};
				if (static_cast<double>(x1 - x0 + 1) * static_cast<double>(y1 - y0 + 1) > static_cast<double>(cells_.size()))
				{
					for (const auto& cell : cells_)
					{
						auto x = static_cast<std::int64_t>(static_cast<std::int32_t>(cell.key >> 32));
						auto y = static_cast<std::int64_t>(static_cast<std::int32_t>(cell.key & 0xffffffffu));
						if (x >= x0 && x <= x1 && y >= y0 && y <= y1)
							visit(x, y, cell);
					}
				}
				else
				{
					for (auto y = y0; y <= y1; ++y)
						for (auto x = x0; x <= x1; ++x)
						{
							if (const auto* cell = cellGrid_.Find(cells_, x, y))
								visit(x, y, *cell);
						}
				}
			}
		}

	private:
		friend std::shared_ptr<const InstanceShapes> LevelInstanceShapes();

		static constexpr double CellSize = 1024.0;
		static std::int64_t CellOf(double coordinate) { return static_cast<std::int64_t>(std::floor(coordinate / CellSize)); }
		static std::uint64_t CellKey(std::int64_t x, std::int64_t y)
		{
			return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(x)) << 32) | static_cast<std::uint32_t>(y);
		}
		void IndexSolids(const level::Level& level);

		struct Model
		{
			/// vcollide_t, as VCollideLoad fills it
			alignas(8) std::byte vcollide[0x20]{};
			void* collide = nullptr;
			int surface = 0;
		};
		std::vector<Model> models_;
		/// All solid instances and solid foliage plants, pre-filtered at map load
		std::vector<Solid> solids_;
		partition::Bounds solidBounds_{{1e300, 1e300, 1e300}, {-1e300, -1e300, -1e300}};
		/// The cells solids reach into, by key: where their solids' indices are in cellSolids_, how many, and their Z span
		struct Cell
		{
			std::uint64_t key;
			std::uint32_t first;
			std::uint32_t count;
			double zMin;
			double zMax;
		};
		std::vector<Cell> cells_;
		level::CellGrid cellGrid_;
		std::vector<std::uint32_t> cellSolids_;
		/// What it was loaded for, to tell without locking
		const level::Level* level_ = nullptr;
		std::weak_ptr<const level::Level> loadedFor_;
	};

	/// The current map's, loaded the first time it's asked for. Null without a GMX map or vphysics. Any thread
	std::shared_ptr<const InstanceShapes> LevelInstanceShapes();

	/// IPhysicsCollision::TraceBox(const Ray_t&, const CPhysCollide*, origin, angles, trace_t*): ray and trace as the engine
	/// lays them out, the collide at the origin
	void TraceCollide(const std::byte* ray, const void* collide, const math::Vector3f& angles, std::byte* trace);
}
