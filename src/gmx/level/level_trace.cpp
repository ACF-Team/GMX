#include "gmx/level/level_trace.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace gmx::level
{
	namespace
	{
		/// CM's DIST_EPSILON
		constexpr double DistEpsilon = 0.03125;
		constexpr double NeverUpdated = -9999.0;
		/// How thick a colliding mesh's triangles are behind their fronts
		constexpr double MeshSlab = 16.0;
		/// A sweep's pieces at most, a longer one's longer
		constexpr int MaxPieces = 4096;

		struct Plane
		{
			math::Vector3d normal;
			double distance = 0.0;
			std::uint32_t material = gmxmap::NoIndex;
		};

		struct Sweep
		{
			math::Vector3d start;
			math::Vector3d end;
			math::Vector3d extents;
			bool ray = false;
			partition::Bounds bounds;
		};

		/// CM_ClipBoxToBrush (engine/cmodel.cpp)
		void ClipToBrush(const Sweep& sweep, const Plane* planes, std::size_t count, std::uint32_t contents, TraceResult& trace)
		{
			double enter = NeverUpdated;
			double leave = 1.0;
			const Plane* clip = nullptr;
			bool getOut = false;
			bool startOut = false;
			for (std::size_t i = 0; i < count; ++i)
			{
				const auto& plane = planes[i];
				double distance = plane.distance;
				if (!sweep.ray)
				{
					// pushed out for the box
					math::Vector3d offset{plane.normal.x < 0.0 ? sweep.extents.x : -sweep.extents.x,
						plane.normal.y < 0.0 ? sweep.extents.y : -sweep.extents.y, plane.normal.z < 0.0 ? sweep.extents.z : -sweep.extents.z};
					distance -= math::Dot(offset, plane.normal);
				}
				double d1 = math::Dot(sweep.start, plane.normal) - distance;
				double d2 = math::Dot(sweep.end, plane.normal) - distance;
				if (d2 > 0.0)
					getOut = true;
				if (d1 > 0.0)
					startOut = true;
				// completely in front of it: no intersection with the brush
				if (d1 > 0.0 && (d2 >= DistEpsilon || d2 >= d1))
					return;
				if (d1 <= 0.0 && d2 <= 0.0)
					continue;
				if (d1 > d2)
				{
					double fraction = std::max((d1 - DistEpsilon) / (d1 - d2), 0.0);
					if (fraction > enter)
					{
						enter = fraction;
						clip = &plane;
					}
				}
				else
				{
					double fraction = std::min((d1 + DistEpsilon) / (d1 - d2), 1.0);
					leave = std::min(leave, fraction);
				}
			}

			if (!startOut)
			{
				trace.startSolid = true;
				trace.contents = contents;
				if (!getOut)
				{
					trace.allSolid = true;
					trace.fraction = 0.0;
					trace.fractionLeftSolid = 1.0;
				}
				else if (leave != 1.0 && leave > trace.fractionLeftSolid)
				{
					trace.fractionLeftSolid = leave;
					if (trace.fraction <= leave)
					{
						trace.fraction = 1.0;
						trace.material = gmxmap::NoIndex;
					}
				}
				return;
			}
			if (enter < leave && enter > NeverUpdated && enter < trace.fraction && clip)
			{
				trace.fraction = std::max(enter, 0.0);
				trace.normal = clip->normal;
				trace.distance = clip->distance;
				trace.contents = contents;
				trace.material = clip->material;
			}
		}

		bool Overlap(const partition::Bounds& a, const partition::Bounds& b)
		{
			return a.min.x <= b.max.x && a.max.x >= b.min.x && a.min.y <= b.max.y && a.max.y >= b.min.y && a.min.z <= b.max.z &&
				a.max.z >= b.min.z;
		}

		void TracePieces(const Level& level, const Sweep& sweep, const partition::Bounds& region, std::uint32_t mask, TraceResult& trace)
		{
			std::vector<Plane> planes;
			level.ForEachTileTouching(region, [&](const gmxmap::Tile& tile) {
				if (trace.allSolid)
					return;
				auto corner = level.Corner(tile);
				for (std::uint32_t p = 0; p < tile.pieceCount && !trace.allSolid; ++p)
				{
					auto hullIndex = level.pieces[tile.pieceFirst + p].hull;
					const auto& hull = level.hulls[hullIndex];
					if (!(hull.contents & mask))
						continue;
					const auto& local = level.hullBounds[hullIndex];
					if (!Overlap({local.min + corner, local.max + corner}, region))
						continue;
					planes.clear();
					for (std::uint32_t k = 0; k < hull.planeCount; ++k)
					{
						const auto& in = level.hullData.planes[hull.planeFirst + k];
						math::Vector3d normal{in.normal[0], in.normal[1], in.normal[2]};
						planes.push_back({normal, in.distance + math::Dot(normal, corner), in.material});
					}
					ClipToBrush(sweep, planes.data(), planes.size(), hull.contents, trace);
				}
			});
		}

		bool Has(const std::array<Plane, 20>& planes, std::size_t count, const math::Vector3d& normal)
		{
			for (std::size_t i = 0; i < count; ++i)
			{
				if (math::Dot(planes[i].normal, normal) > 0.9999)
					return true;
			}
			return false;
		}

		/// The bevels a box needs against a convex of these corners (vbsp's AddBrushBevels): the axial planes it hasn't got,
		/// then planes along the front's edges that touch it
		std::size_t AddBevels(const std::array<math::Vector3d, 6>& corners, const std::array<math::Vector3d, 3>& front, std::uint32_t material,
			std::array<Plane, 20>& out, std::size_t count)
		{
			for (std::size_t axis = 0; axis < 3; ++axis)
			{
				for (double sign : {-1.0, 1.0})
				{
					math::Vector3d normal{};
					normal[axis] = sign;
					if (Has(out, count, normal))
						continue;
					double farthest = -1e300;
					for (const auto& corner : corners)
						farthest = std::max(farthest, math::Dot(normal, corner));
					out[count++] = {normal, farthest, material};
				}
			}
			for (std::size_t e = 0; e < 3 && count < out.size(); ++e)
			{
				auto edge = front[(e + 1) % 3] - front[e];
				for (std::size_t axis = 0; axis < 3 && count < out.size(); ++axis)
				{
					for (double sign : {-1.0, 1.0})
					{
						math::Vector3d unit{};
						unit[axis] = sign;
						auto normal = math::Cross(edge, unit);
						double size = math::Length(normal);
						if (size < 1e-6 * (1.0 + math::Length(edge)))
							continue;
						normal = normal / size;
						if (Has(out, count, normal))
							continue;
						double distance = math::Dot(normal, front[e]);
						bool bevel = true;
						for (const auto& corner : corners)
						{
							if (math::Dot(normal, corner) - distance > 0.1)
							{
								bevel = false;
								break;
							}
						}
						if (bevel && count < out.size())
							out[count++] = {normal, distance, material};
					}
				}
			}
			return count;
		}

		/// A heightfield cell's triangle as a prism down to bottom, with the bevels a box needs. A ray goes without them, as
		/// CM_ClipBoxToBrush skips a brush's bevels for one
		std::size_t PrismPlanes(const std::array<math::Vector3d, 3>& top, double bottom, std::uint32_t material, bool bevels,
			std::array<Plane, 20>& out)
		{
			std::size_t count = 0;
			std::array<math::Vector3d, 6> corners{top[0], top[1], top[2], {top[0].x, top[0].y, bottom}, {top[1].x, top[1].y, bottom},
				{top[2].x, top[2].y, bottom}};

			auto up = math::Cross(top[1] - top[0], top[2] - top[0]);
			if (up.z < 0.0)
				up = -up;
			double length = math::Length(up);
			if (!(length > 0.0))
				return 0;
			up = up / length;
			out[count++] = {up, math::Dot(up, top[0]), material};
			out[count++] = {{0.0, 0.0, -1.0}, -bottom, material};
			for (std::size_t e = 0; e < 3; ++e)
			{
				const auto& a = top[e];
				const auto& b = top[(e + 1) % 3];
				const auto& c = top[(e + 2) % 3];
				math::Vector3d side{b.y - a.y, a.x - b.x, 0.0};
				double size = math::Length(side);
				if (!(size > 0.0))
					continue;
				side = side / size;
				if (math::Dot(side, c - a) > 0.0)
					side = -side;
				if (!Has(out, count, side))
					out[count++] = {side, math::Dot(side, a), material};
			}
			return bevels ? AddBevels(corners, top, material, out, count) : count;
		}

		/// A colliding mesh's triangle as a slab depth thick behind its front (the way facing faces), with the bevels a box needs.
		/// None for a ray
		std::size_t SlabPlanes(const std::array<math::Vector3d, 3>& front, const math::Vector3d& facing, double depth, std::uint32_t material,
			bool bevels, std::array<Plane, 20>& out)
		{
			auto normal = math::Cross(front[1] - front[0], front[2] - front[0]);
			double length = math::Length(normal);
			if (!(length > 0.0))
				return 0;
			normal = normal / length;
			if (math::Dot(normal, facing) < 0.0)
				normal = -normal;
			auto back = normal * depth;
			std::array<math::Vector3d, 6> corners{front[0], front[1], front[2], front[0] - back, front[1] - back, front[2] - back};
			std::size_t count = 0;
			out[count++] = {normal, math::Dot(normal, front[0]), material};
			out[count++] = {-normal, -math::Dot(normal, front[0]) + depth, material};
			for (std::size_t e = 0; e < 3; ++e)
			{
				const auto& a = front[e];
				const auto& b = front[(e + 1) % 3];
				const auto& c = front[(e + 2) % 3];
				auto side = math::Cross(b - a, normal);
				double size = math::Length(side);
				if (!(size > 0.0))
					continue;
				side = side / size;
				if (math::Dot(side, c - a) > 0.0)
					side = -side;
				if (!Has(out, count, side))
					out[count++] = {side, math::Dot(side, a), material};
			}
			return bevels ? AddBevels(corners, front, material, out, count) : count;
		}

		/// A triangle soup's triangles from a corner, each a slab MeshSlab thick. vertex(i) gives the i-th index's position
		/// and packed normal, run(k) the box of the k-th run of runSize triangles, or null without runs
		template <class VertexAt, class RunAt>
		void TraceTriangles(const Sweep& sweep, const partition::Bounds& region, const math::Vector3d& corner, std::uint32_t material,
			std::uint32_t indexCount, std::uint32_t runSize, VertexAt&& vertex, RunAt&& run, TraceResult& trace)
		{
			std::array<Plane, 20> planes;
			// the region from the corner in floats, a little bigger: a triangle's box is tested there before anything is made of it
			float lo[3], hi[3];
			for (std::size_t axis = 0; axis < 3; ++axis)
			{
				lo[axis] = static_cast<float>(region.min[axis] - corner[axis] - MeshSlab) - 1.0f;
				hi[axis] = static_cast<float>(region.max[axis] - corner[axis] + MeshSlab) + 1.0f;
			}
			auto outside = [&](const float* min, const float* max) {
				return max[0] < lo[0] || min[0] > hi[0] || max[1] < lo[1] || min[1] > hi[1] || max[2] < lo[2] || min[2] > hi[2];
			};
			for (std::uint32_t t = 0; t + 2 < indexCount && !trace.allSolid; t += 3)
			{
				// a whole run of triangles at a time where it's away from the region
				auto triangle = t / 3;
				if (triangle % runSize == 0)
				{
					if (const auto* box = run(triangle / runSize); box && outside(box->min, box->max))
					{
						t += (runSize - 1) * 3;
						continue;
					}
				}
				std::array<ShapeVertex, 3> shapes{vertex(t), vertex(t + 1), vertex(t + 2)};
				float min[3], max[3];
				for (std::size_t axis = 0; axis < 3; ++axis)
				{
					auto a = shapes[0].position[axis], b = shapes[1].position[axis], c = shapes[2].position[axis];
					min[axis] = a < b ? (a < c ? a : c) : (b < c ? b : c);
					max[axis] = a > b ? (a > c ? a : c) : (b > c ? b : c);
				}
				if (outside(min, max))
					continue;
				std::array<math::Vector3d, 3> front;
				math::Vector3d facing{};
				partition::Bounds bounds{{1e300, 1e300, 1e300}, {-1e300, -1e300, -1e300}};
				for (std::uint32_t k = 0; k < 3; ++k)
				{
					const auto& v = shapes[k];
					front[k] = corner + math::Vector3d{v.position[0], v.position[1], v.position[2]};
					float nx = 0, ny = 0, nz = 0;
					gmxmap::UnpackNormal(v.normal, nx, ny, nz);
					facing += math::Vector3d{nx, ny, nz};
					for (std::size_t axis = 0; axis < 3; ++axis)
					{
						bounds.min[axis] = std::min(bounds.min[axis], front[k][axis] - MeshSlab);
						bounds.max[axis] = std::max(bounds.max[axis], front[k][axis] + MeshSlab);
					}
				}
				if (!Overlap(bounds, region))
					continue;
				auto count = SlabPlanes(front, facing, MeshSlab, material, !sweep.ray, planes);
				if (count)
					ClipToBrush(sweep, planes.data(), count, gmxmap::ContentsSolid, trace);
			}
		}

		void TraceMeshes(const Level& level, const Sweep& sweep, const partition::Bounds& region, std::uint32_t mask, TraceResult& trace)
		{
			if (!(mask & gmxmap::ContentsSolid))
				return;
			math::Vector3d slab{MeshSlab, MeshSlab, MeshSlab};
			level.ForEachTileTouching(region, [&](const gmxmap::Tile& tile) {
				auto corner = level.Corner(tile);
				for (std::uint32_t m = 0; m < tile.meshCount && !trace.allSolid; ++m)
				{
					auto meshIndex = tile.meshFirst + m;
					const auto& mesh = level.meshes[meshIndex];
					if (!(mesh.flags & gmxmap::MeshCollides))
						continue;
					const auto& local = level.meshBounds[meshIndex];
					if (!Overlap({local.min + corner - slab, local.max + corner + slab}, region))
						continue;
					TraceTriangles(
						sweep, region, corner, mesh.material, mesh.indexCount, Level::TrianglesPerRun,
						[&](std::uint32_t i) { return level.Shape(mesh.vertexFirst + level.indices[mesh.indexFirst + i]); },
						[&](std::uint32_t k) { return meshIndex < level.meshRuns.size() ? &level.triangleRuns[level.meshRuns[meshIndex] + k] : nullptr; },
						trace);
				}
			});
			// the sweeps' cells, made for the trace when they aren't held
			level.sweeps.ForEachCellTouching({region.min - slab, region.max + slab}, [&](std::uint32_t cell) {
				if (trace.allSolid)
					return;
				auto built = level.sweeps.Built(cell);
				for (std::size_t p = 0; p < built->parts.size() && !trace.allSolid; ++p)
				{
					const auto& part = built->parts[p];
					if (!part.collides)
						continue;
					const auto& runs = built->runs[p];
					TraceTriangles(
						sweep, region, built->corner, part.material, static_cast<std::uint32_t>(part.indices.size()), BuiltSweeps::TrianglesPerRun,
						[&](std::uint32_t i) {
							const auto& vertex = built->vertices[part.indices[i]];
							return ShapeVertex{{vertex.position[0], vertex.position[1], vertex.position[2]}, vertex.normal};
						},
						[&](std::uint32_t k) { return &runs[k]; }, trace);
				}
			});
		}

		/// The cells of a row the box from start by delta to end, extents half its size, can touch, from first to last.
		/// In a heightmap's own axes from a chunk's corner
		bool RowSpan(const math::Vector3d& start, const math::Vector3d& end, const math::Vector3d& extents, double rowLow, double rowHigh,
			double spacing, std::uint32_t lastCell, std::uint32_t& first, std::uint32_t& last)
		{
			double low = rowLow - extents.y;
			double high = rowHigh + extents.y;
			double t0 = 0.0, t1 = 1.0;
			double dy = end.y - start.y;
			if (std::abs(dy) < 1e-12)
			{
				if (start.y < low || start.y > high)
					return false;
			}
			else
			{
				double a = (low - start.y) / dy;
				double b = (high - start.y) / dy;
				t0 = std::max(t0, std::min(a, b));
				t1 = std::min(t1, std::max(a, b));
				if (t0 > t1)
					return false;
			}
			double x0 = start.x + (end.x - start.x) * t0;
			double x1 = start.x + (end.x - start.x) * t1;
			double from = (std::min(x0, x1) - extents.x) / spacing;
			double to = (std::max(x0, x1) + extents.x) / spacing;
			if (to < 0.0 || from > lastCell + 1.0)
				return false;
			first = static_cast<std::uint32_t>(std::clamp(std::floor(from), 0.0, static_cast<double>(lastCell)));
			last = static_cast<std::uint32_t>(std::clamp(std::floor(to), 0.0, static_cast<double>(lastCell)));
			return true;
		}

		void TraceGround(const Level& level, const Sweep& sweep, const partition::Bounds& region, std::uint32_t mask, TraceResult& trace)
		{
			if (level.chunks.empty() || !(mask & gmxmap::ContentsSolid))
				return;
			std::array<Plane, 20> planes;
			// a chunk's prisms reach under it
			partition::Bounds reach = region;
			reach.max.z += DeepestGround(level);
			level.ForEachChunkTouching(reach, [&](const Chunk& chunk) {
				if (trace.allSolid)
					return;
				const auto& heightmap = level.HeightmapOf(chunk);
				double depth = DepthOf(heightmap);
				if (region.max.z < chunk.bounds.min.z - depth || region.min.z > chunk.bounds.max.z)
					return;
				const bool holes = (heightmap.record.flags & gmxmap::HeightmapHolesCollide) != 0;
				const std::uint32_t cells = heightmap.record.chunkCells;
				// the sweep in the heightmap's axes from the chunk's corner, its box as wide as it reaches along them
				auto corner = heightmap.Point(chunk.record.x * double(cells), chunk.record.y * double(cells), 0.0);
				auto toLocal = [&](const math::Vector3d& p) {
					auto d = p - corner;
					return math::Vector3d{math::Dot(d, heightmap.axes[0]), math::Dot(d, heightmap.axes[1]), math::Dot(d, heightmap.axes[2])};
				};
				auto start = toLocal(sweep.start), end = toLocal(sweep.end);
				math::Vector3d extents;
				for (std::size_t a = 0; a < 3; ++a)
					extents[a] = std::abs(heightmap.axes[a].x) * sweep.extents.x + std::abs(heightmap.axes[a].y) * sweep.extents.y +
						std::abs(heightmap.axes[a].z) * sweep.extents.z;
				const double sx = heightmap.record.spacing[0], sy = heightmap.record.spacing[1];
				for (std::uint32_t j = 0; j < cells && !trace.allSolid; ++j)
				{
					std::uint32_t first = 0, last = 0;
					if (!RowSpan(start, end, extents, j * sy, (j + 1) * sy, sx, cells - 1, first, last))
						continue;
					for (auto i = first; i <= last && !trace.allSolid; ++i)
					{
						if (holes && level.IsHole(chunk, i, j))
							continue;
						auto p00 = level.PointWorld(chunk, i, j);
						auto p10 = level.PointWorld(chunk, i + 1, j);
						auto p11 = level.PointWorld(chunk, i + 1, j + 1);
						auto p01 = level.PointWorld(chunk, i, j + 1);
						double cellLow = std::min({p00.z, p10.z, p11.z, p01.z});
						double cellHigh = std::max({p00.z, p10.z, p11.z, p01.z});
						const auto* cut = chunk.view.Cut(i, j);
						if (!cut && (region.max.z < cellLow - depth || region.min.z > cellHigh))
							continue;
						auto material = CellMaterial(level, chunk, i, j);
						if (cut)
						{
							const double cellsX = chunk.record.x * double(cells), cellsY = chunk.record.y * double(cells);
							level.ForEachCellTriangle(chunk, i, j, [&](const Level::GroundPoint& a, const Level::GroundPoint& b, const Level::GroundPoint& c) {
								std::array triangle{heightmap.Point(cellsX + a.u, cellsY + a.v, a.h), heightmap.Point(cellsX + b.u, cellsY + b.v, b.h),
									heightmap.Point(cellsX + c.u, cellsY + c.v, c.h)};
								double low = std::min({triangle[0].z, triangle[1].z, triangle[2].z});
								double high = std::max({triangle[0].z, triangle[1].z, triangle[2].z});
								if (trace.allSolid || region.max.z < low - depth || region.min.z > high)
									return;
								auto count = PrismPlanes(triangle, low - depth, material, !sweep.ray, planes);
								if (count)
									ClipToBrush(sweep, planes.data(), count, gmxmap::ContentsSolid, trace);
							});
							continue;
						}
						for (const auto& triangle : {std::array{p00, p10, p11}, std::array{p00, p11, p01}})
						{
							auto count = PrismPlanes(triangle, cellLow - depth, material, !sweep.ray, planes);
							if (count)
								ClipToBrush(sweep, planes.data(), count, gmxmap::ContentsSolid, trace);
						}
					}
				}
			});
		}

		void TraceSeas(const Level& level, const Sweep& sweep, std::uint32_t mask, TraceResult& trace)
		{
			for (const auto& sea : level.seas)
			{
				if (!(sea.contents & mask) || trace.allSolid)
					continue;
				partition::Bounds box{{sea.areaMin[0], sea.areaMin[1], sea.bottom}, {sea.areaMax[0], sea.areaMax[1], sea.surface}};
				if (!Overlap(box, sweep.bounds))
					continue;
				std::array<Plane, 6> planes{
					Plane{{0, 0, 1}, sea.surface, sea.surfaceMaterial},
					Plane{{0, 0, -1}, -sea.bottom, sea.surfaceMaterial},
					Plane{{1, 0, 0}, sea.areaMax[0], sea.surfaceMaterial},
					Plane{{-1, 0, 0}, -sea.areaMin[0], sea.surfaceMaterial},
					Plane{{0, 1, 0}, sea.areaMax[1], sea.surfaceMaterial},
					Plane{{0, -1, 0}, -sea.areaMin[1], sea.surfaceMaterial},
				};
				ClipToBrush(sweep, planes.data(), planes.size(), sea.contents, trace);
			}
		}

		bool InsideHull(const Level& level, const gmxmap::Hull& hull, const math::Vector3d& local)
		{
			for (std::uint32_t k = 0; k < hull.planeCount; ++k)
			{
				const auto& plane = level.hullData.planes[hull.planeFirst + k];
				if (plane.normal[0] * local.x + plane.normal[1] * local.y + plane.normal[2] * local.z - plane.distance > 0.0)
					return false;
			}
			return true;
		}
	}

	bool SweepWithin(const Level& level, const math::Vector3d& start, const math::Vector3d& delta, const math::Vector3d& extents, double& enter,
		double& leave)
	{
		enter = 0.0;
		leave = 1.0;
		for (std::size_t axis = 0; axis < 3; ++axis)
		{
			// the ground's prisms reach under its chunks
			double low = level.extent.min[axis] - (axis == 2 ? DeepestGround(level) : 0.0) - extents[axis] - 1.0;
			double high = level.extent.max[axis] + extents[axis] + 1.0;
			if (delta[axis] == 0.0)
			{
				if (!(start[axis] >= low && start[axis] <= high))
					return false;
				continue;
			}
			double a = (low - start[axis]) / delta[axis];
			double b = (high - start[axis]) / delta[axis];
			enter = std::max(enter, std::min(a, b));
			leave = std::min(leave, std::max(a, b));
		}
		return enter <= leave;
	}

	int PiecesOf(const Level& level, const math::Vector3d& delta, double enter, double leave, const math::Vector3d& extents)
	{
		// hypot: squaring a part past 1e154 overflows
		auto part = delta * (leave - enter);
		double length = std::hypot(part.x, part.y, part.z);
		// no shorter than the box is wide: a piece reaches its extents past each end, shorter ones would look at the same tiles
		double piece = std::max({level.TileSize(), 1.0, 2.0 * std::abs(extents.x), 2.0 * std::abs(extents.y), 2.0 * std::abs(extents.z)});
		return static_cast<int>(std::clamp(std::ceil(length / piece), 1.0, static_cast<double>(MaxPieces)));
	}

	TraceResult Trace(const Level& level, const math::Vector3d& start, const math::Vector3d& delta, const math::Vector3d& extents,
		std::uint32_t mask)
	{
		Sweep sweep;
		sweep.start = start;
		sweep.end = start + delta;
		sweep.extents = extents;
		sweep.ray = extents.x == 0.0 && extents.y == 0.0 && extents.z == 0.0;
		for (std::size_t axis = 0; axis < 3; ++axis)
		{
			sweep.bounds.min[axis] = std::min(sweep.start[axis], sweep.end[axis]) - extents[axis] - 1.0;
			sweep.bounds.max[axis] = std::max(sweep.start[axis], sweep.end[axis]) + extents[axis] + 1.0;
		}
		TraceResult trace;
		for (std::size_t axis = 0; axis < 3; ++axis)
		{
			if (!std::isfinite(start[axis]) || !std::isfinite(delta[axis]) || !std::isfinite(extents[axis]))
				return trace;
		}
		double enter = 0.0, leave = 0.0;
		int pieces = SweepWithin(level, start, delta, extents, enter, leave) ? PiecesOf(level, delta, enter, leave, extents) : 0;

		// along that a piece about a tile long at a time, what each piece's box reaches clipped against the whole sweep.
		// A hit before a piece's end is the nearest: what's past it isn't looked at
		for (int k = 0; k < pieces && !trace.allSolid; ++k)
		{
			double from = enter + (leave - enter) * k / pieces, to = enter + (leave - enter) * (k + 1) / pieces;
			auto a = start + delta * from, b = start + delta * to;
			partition::Bounds region;
			for (std::size_t axis = 0; axis < 3; ++axis)
			{
				region.min[axis] = std::max(std::min(a[axis], b[axis]) - extents[axis] - 1.0, sweep.bounds.min[axis]);
				region.max[axis] = std::min(std::max(a[axis], b[axis]) + extents[axis] + 1.0, sweep.bounds.max[axis]);
			}
			TracePieces(level, sweep, region, mask, trace);
			if (!trace.allSolid)
				TraceMeshes(level, sweep, region, mask, trace);
			if (!trace.allSolid)
				TraceGround(level, sweep, region, mask, trace);
			if (trace.fraction <= to)
				break;
		}
		if (!trace.allSolid)
			TraceSeas(level, sweep, mask, trace);
		return trace;
	}

	std::uint32_t PointContents(const Level& level, const math::Vector3d& point)
	{
		std::uint32_t contents = 0;
		level.ForEachTileTouching({point, point}, [&](const gmxmap::Tile& tile) {
			auto corner = level.Corner(tile);
			auto local = point - corner;
			for (std::uint32_t p = 0; p < tile.pieceCount; ++p)
			{
				auto hullIndex = level.pieces[tile.pieceFirst + p].hull;
				const auto& bounds = level.hullBounds[hullIndex];
				if (local.x < bounds.min.x || local.y < bounds.min.y || local.z < bounds.min.z || local.x > bounds.max.x ||
					local.y > bounds.max.y || local.z > bounds.max.z)
					continue;
				const auto& hull = level.hulls[hullIndex];
				if (InsideHull(level, hull, local))
					contents |= hull.contents;
			}
		});
		for (const auto* chunk : level.ChunksAt(point.x, point.y))
		{
			if (auto ground = level.ChunkHeight(*chunk, point.x, point.y);
				ground && point.z < *ground && point.z > *ground - DepthOf(level.HeightmapOf(*chunk)))
				contents |= gmxmap::ContentsSolid;
		}
		if (!(contents & gmxmap::ContentsSolid))
		{
			for (const auto& sea : level.seas)
			{
				if (point.x >= sea.areaMin[0] && point.x <= sea.areaMax[0] && point.y >= sea.areaMin[1] && point.y <= sea.areaMax[1] &&
					point.z >= sea.bottom && point.z <= sea.surface)
					contents |= sea.contents;
			}
		}
		return contents;
	}

	std::uint32_t CellMaterial(const Level& level, const Chunk& chunk, std::uint32_t i, std::uint32_t j)
	{
		const auto& level0 = chunk.view.levels[0];
		int best = 0, most = -1;
		for (int k = 0; k < chunk.view.slotCount; ++k)
		{
			int amount = level0.Amount(k, i, j);
			if (amount > most)
			{
				most = amount;
				best = k;
			}
		}
		return level.HeightmapOf(chunk).slots[chunk.view.slots[best]];
	}

	double DeepestGround(const Level& level)
	{
		double deepest = GroundDepth;
		for (const auto& heightmap : level.heightmaps)
			deepest = std::max(deepest, DepthOf(heightmap));
		return deepest;
	}
}
