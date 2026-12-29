#include "gmx/level/surface_patches.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace gmx::level
{
	namespace
	{
		struct Corner
		{
			math::Vector3d position;
			float lightmap[2] = {};
		};

		/// Front of a triangle wound clockwise seen from the front
		math::Vector3d FrontOf(const math::Vector3d& a, const math::Vector3d& b, const math::Vector3d& c)
		{
			auto normal = math::Cross(c - a, b - a);
			double length = math::Length(normal);
			return length > 0.0 ? normal / length : math::Vector3d{};
		}

		bool Overlaps(const partition::Bounds& box, const math::Vector3d& a, const math::Vector3d& b, const math::Vector3d& c)
		{
			for (std::size_t axis = 0; axis < 3; ++axis)
			{
				if (std::max({a[axis], b[axis], c[axis]}) < box.min[axis] || std::min({a[axis], b[axis], c[axis]}) > box.max[axis])
					return false;
			}
			return true;
		}

		/// Each triangle reaching into the box: its corners, front, page and bumped map width
		template <class Fn>
		void ForEachTriangle(const Level& level, const LightLayout* light, const partition::Bounds& box, Fn&& fn)
		{
			auto pageSize = [&](int page) {
				return light && page >= 0 && static_cast<std::size_t>(page) < light->pageSizes.size() ? light->pageSizes[static_cast<std::size_t>(page)]
																										: std::pair{1, 1};
			};
			level.ForEachTileTouching(box, [&](const gmxmap::Tile& tile) {
				auto corner = level.Corner(tile);
				for (std::uint32_t m = 0; m < tile.meshCount; ++m)
				{
					auto meshIndex = tile.meshFirst + m;
					const auto& mesh = level.meshes[meshIndex];
					if (mesh.flags & gmxmap::MeshTranslucent)
						continue;
					if (meshIndex < level.meshBounds.size())
					{
						const auto& local = level.meshBounds[meshIndex];
						if (!partition::Overlaps({local.min + corner, local.max + corner}, box))
							continue;
					}
					LightPlace place;
					if (light && meshIndex < light->meshes.size())
						place = light->meshes[meshIndex];
					auto [width, height] = pageSize(place.page);
					const bool needLight = light && place.page >= 0;
					const std::uint32_t mainRoot =
						meshIndex < level.meshBvhRoots.size() ? level.meshBvhRoots[meshIndex] : gmxmap::NoIndex;
					const std::uint32_t sliverRoot =
						meshIndex < level.meshSliverBvhRoots.size() ? level.meshSliverBvhRoots[meshIndex] : gmxmap::NoIndex;
					const bool hasBvh = mainRoot != gmxmap::NoIndex || sliverRoot != gmxmap::NoIndex;

					// Visit each triangle index overlapping box using the mesh BVH when available
					auto forEachMeshTri = [&](auto&& visitTri) {
						if (!hasBvh)
						{
							for (std::uint32_t i = 0; i + 2 < mesh.indexCount; i += 3)
								visitTri(i / 3);
							return;
						}
						const float bmin[3] = {static_cast<float>(box.min.x - corner.x) - 1e-2f,
							static_cast<float>(box.min.y - corner.y) - 1e-2f, static_cast<float>(box.min.z - corner.z) - 1e-2f};
						const float bmax[3] = {static_cast<float>(box.max.x - corner.x) + 1e-2f,
							static_cast<float>(box.max.y - corner.y) + 1e-2f, static_cast<float>(box.max.z - corner.z) + 1e-2f};
						auto overlapsLocal = [&](const float nmin[3], const float nmax[3]) {
							return nmax[0] >= bmin[0] && nmin[0] <= bmax[0] && nmax[1] >= bmin[1] && nmin[1] <= bmax[1] &&
								nmax[2] >= bmin[2] && nmin[2] <= bmax[2];
						};
						std::array<std::uint32_t, 96> fixedStack;
						std::size_t sp = 0;
						std::vector<std::uint32_t> overflow;
						auto push = [&](std::uint32_t idx) {
							if (sp < fixedStack.size())
								fixedStack[sp++] = idx;
							else
								overflow.push_back(idx);
						};
						for (std::uint32_t root : {mainRoot, sliverRoot})
						{
							if (root == gmxmap::NoIndex || !overlapsLocal(level.meshBvhNodes[root].min, level.meshBvhNodes[root].max))
								continue;
							push(root);
							while (sp > 0 || !overflow.empty())
							{
								std::uint32_t at = !overflow.empty() ? (overflow.back()) : fixedStack[--sp];
								if (!overflow.empty())
									overflow.pop_back();
								const auto& node = level.meshBvhNodes[at];
								if (node.count == 0)
								{
									std::uint32_t leftIdx = at + 1;
									std::uint32_t rightIdx = node.first;
									if (overlapsLocal(level.meshBvhNodes[rightIdx].min, level.meshBvhNodes[rightIdx].max))
										push(rightIdx);
									if (overlapsLocal(level.meshBvhNodes[leftIdx].min, level.meshBvhNodes[leftIdx].max))
										push(leftIdx);
									continue;
								}
								for (std::uint32_t k = node.first; k < node.first + node.count; ++k)
									visitTri(level.meshBvhTriangles[k]);
							}
						}
					};

					if (!needLight)
					{
						// Fast path: shadows, nearest-normal queries, and live-lit maps don't need ZSTD mesh decompression
						auto shapeAt = [&](std::uint32_t index) {
							const auto v = level.Shape(mesh.vertexFirst + level.indices[mesh.indexFirst + index]);
							Corner out;
							out.position = corner + math::Vector3d{v.position[0], v.position[1], v.position[2]};
							return out;
						};
						forEachMeshTri([&](std::uint32_t tri) {
							std::uint32_t i = tri * 3;
							auto a = shapeAt(i), b = shapeAt(i + 1), c = shapeAt(i + 2);
							if (!Overlaps(box, a.position, b.position, c.position))
								return;
							fn(a, b, c, FrontOf(a.position, b.position, c.position), place.page, place.mapWidth, width);
						});
						continue;
					}

					// Lightmapped path: collect overlapping triangles from shapes before paying for ZSTD decompression
					thread_local std::vector<std::uint32_t> hitTris;
					hitTris.clear();
					forEachMeshTri([&](std::uint32_t tri) {
						std::uint32_t i = tri * 3;
						const auto v0 = level.Shape(mesh.vertexFirst + level.indices[mesh.indexFirst + i]);
						const auto v1 = level.Shape(mesh.vertexFirst + level.indices[mesh.indexFirst + i + 1]);
						const auto v2 = level.Shape(mesh.vertexFirst + level.indices[mesh.indexFirst + i + 2]);
						auto p0 = corner + math::Vector3d{v0.position[0], v0.position[1], v0.position[2]};
						auto p1 = corner + math::Vector3d{v1.position[0], v1.position[1], v1.position[2]};
						auto p2 = corner + math::Vector3d{v2.position[0], v2.position[1], v2.position[2]};
						if (Overlaps(box, p0, p1, p2))
							hitTris.push_back(tri);
					});
					if (hitTris.empty())
						continue;

					thread_local std::vector<gmxmap::Vertex> vertices;
					thread_local std::vector<std::uint16_t> indices;
					level.MeshGeometry(meshIndex, false, vertices, indices);
					if (vertices.empty())
						continue;
					auto at = [&](std::uint32_t index) {
						const auto& v = vertices[indices[index]];
						Corner out;
						out.position = corner + math::Vector3d{v.position[0], v.position[1], v.position[2]};
						out.lightmap[0] = static_cast<float>((place.x + v.luxel[0]) / width);
						out.lightmap[1] = static_cast<float>((place.y + v.luxel[1]) / height);
						return out;
					};
					for (std::uint32_t tri : hitTris)
					{
						std::uint32_t i = tri * 3;
						auto a = at(i), b = at(i + 1), c = at(i + 2);
						fn(a, b, c, FrontOf(a.position, b.position, c.position), place.page, place.mapWidth, width);
					}
				}
			});

			// the sweeps' cells, each triangle lit by the ground under its middle
			level.sweeps.ForEachCellTouching(box, [&](std::uint32_t cell) {
				auto built = level.sweeps.Built(cell);
				std::uint32_t under = gmxmap::NoIndex;
				for (const auto& part : built->parts)
				{
					if (part.material < level.materials.size() && (level.materials[part.material].flags & gmxmap::MaterialTranslucent))
						continue;
					for (std::size_t i = 0; i + 2 < part.indices.size(); i += 3)
					{
						Corner corners[3];
						for (int k = 0; k < 3; ++k)
						{
							const auto& v = built->vertices[part.indices[i + k]];
							corners[k].position = built->corner + math::Vector3d{v.position[0], v.position[1], v.position[2]};
						}
						if (!Overlaps(box, corners[0].position, corners[1].position, corners[2].position))
							continue;
						LightPlace place;
						int width = 1;
						under = GroundLightAt(level, (corners[0].position + corners[1].position + corners[2].position) / 3.0, under).chunk;
						if (light && under < light->chunks.size())
						{
							place = light->chunks[under];
							auto [pageWidth, pageHeight] = pageSize(place.page);
							width = pageWidth;
							double perCell = place.luxelsPerCell > 0.0 ? place.luxelsPerCell : 1.0;
							for (auto& corner : corners)
							{
								auto at = GroundLightIn(level, under, corner.position);
								corner.lightmap[0] = static_cast<float>((place.x + at.u * perCell + 0.5) / pageWidth);
								corner.lightmap[1] = static_cast<float>((place.y + at.v * perCell + 0.5) / pageHeight);
							}
						}
						fn(corners[0], corners[1], corners[2], FrontOf(corners[0].position, corners[1].position, corners[2].position), place.page,
							place.mapWidth, width);
					}
				}
			});

			level.ForEachChunkTouching(box, [&](const Chunk& chunk) {
				const auto& heightmap = level.HeightmapOf(chunk);
				const double cells = heightmap.record.chunkCells;
				auto chunkIndex = static_cast<std::size_t>(&chunk - level.chunks.data());
				LightPlace place;
				if (light && chunkIndex < light->chunks.size())
					place = light->chunks[chunkIndex];
				auto [width, height] = pageSize(place.page);
				double perCell = place.luxelsPerCell > 0.0 ? place.luxelsPerCell : 1.0;
				// the box's cells, from its corners in the heightmap's axes
				double u0 = 1e300, u1 = -1e300, v0 = 1e300, v1 = -1e300;
				for (int c = 0; c < 8; ++c)
				{
					auto local = heightmap.Local({(c & 1) ? box.max.x : box.min.x, (c & 2) ? box.max.y : box.min.y, (c & 4) ? box.max.z : box.min.z});
					u0 = std::min(u0, local.x), u1 = std::max(u1, local.x), v0 = std::min(v0, local.y), v1 = std::max(v1, local.y);
				}
				u0 -= chunk.record.x * cells, u1 -= chunk.record.x * cells, v0 -= chunk.record.y * cells, v1 -= chunk.record.y * cells;
				if (u1 < 0.0 || v1 < 0.0 || u0 > cells || v0 > cells)
					return;
				auto i0 = static_cast<std::uint32_t>(std::clamp(std::floor(u0), 0.0, cells - 1.0));
				auto i1 = static_cast<std::uint32_t>(std::clamp(std::floor(u1), 0.0, cells - 1.0));
				auto j0 = static_cast<std::uint32_t>(std::clamp(std::floor(v0), 0.0, cells - 1.0));
				auto j1 = static_cast<std::uint32_t>(std::clamp(std::floor(v1), 0.0, cells - 1.0));
				auto point = [&](const Level::GroundPoint& p) {
					Corner out;
					out.position = heightmap.Point(chunk.record.x * cells + p.u, chunk.record.y * cells + p.v, p.h);
					out.lightmap[0] = static_cast<float>((place.x + p.u * perCell + 0.5) / width);
					out.lightmap[1] = static_cast<float>((place.y + p.v * perCell + 0.5) / height);
					return out;
				};
				for (auto j = j0; j <= j1; ++j)
				{
					for (auto i = i0; i <= i1; ++i)
					{
						level.ForEachCellTriangle(chunk, i, j, [&](const Level::GroundPoint& pa, const Level::GroundPoint& pb, const Level::GroundPoint& pc) {
							auto a = point(pa), b = point(pb), c = point(pc);
							if (Overlaps(box, a.position, b.position, c.position))
								fn(a, b, c, FrontOf(a.position, b.position, c.position), place.page, place.mapWidth, width);
						});
					}
				}
			});
		}

		Corner Between(const Corner& a, const Corner& b, double t)
		{
			Corner out;
			out.position = a.position + (b.position - a.position) * t;
			for (int k = 0; k < 2; ++k)
				out.lightmap[k] = static_cast<float>(a.lightmap[k] + (b.lightmap[k] - a.lightmap[k]) * t);
			return out;
		}

		/// Sutherland-Hodgman, one plane at a time
		void Cut(std::vector<Corner>& polygon, std::span<const ClipPlane> planes)
		{
			std::vector<Corner> next;
			for (const auto& plane : planes)
			{
				if (polygon.empty())
					return;
				next.clear();
				for (std::size_t k = 0; k < polygon.size(); ++k)
				{
					const auto& a = polygon[k];
					const auto& b = polygon[(k + 1) % polygon.size()];
					double da = math::Dot(plane.normal, a.position) + plane.distance;
					double db = math::Dot(plane.normal, b.position) + plane.distance;
					if (da >= 0.0)
						next.push_back(a);
					if ((da >= 0.0) != (db >= 0.0))
						next.push_back(Between(a, b, da / (da - db)));
				}
				polygon.swap(next);
			}
		}

		math::Vector3d ClosestOnTriangle(const math::Vector3d& p, const math::Vector3d& a, const math::Vector3d& b, const math::Vector3d& c)
		{
			auto ab = b - a, ac = c - a, ap = p - a;
			double d1 = math::Dot(ab, ap), d2 = math::Dot(ac, ap);
			if (d1 <= 0.0 && d2 <= 0.0)
				return a;
			auto bp = p - b;
			double d3 = math::Dot(ab, bp), d4 = math::Dot(ac, bp);
			if (d3 >= 0.0 && d4 <= d3)
				return b;
			double vc = d1 * d4 - d3 * d2;
			if (vc <= 0.0 && d1 >= 0.0 && d3 <= 0.0)
				return a + ab * (d1 / (d1 - d3));
			auto cp = p - c;
			double d5 = math::Dot(ab, cp), d6 = math::Dot(ac, cp);
			if (d6 >= 0.0 && d5 <= d6)
				return c;
			double vb = d5 * d2 - d1 * d6;
			if (vb <= 0.0 && d2 >= 0.0 && d6 <= 0.0)
				return a + ac * (d2 / (d2 - d6));
			double va = d3 * d6 - d5 * d4;
			if (va <= 0.0 && (d4 - d3) >= 0.0 && (d5 - d6) >= 0.0)
				return b + (c - b) * ((d4 - d3) / ((d4 - d3) + (d5 - d6)));
			double denominator = 1.0 / (va + vb + vc);
			return a + ab * (vb * denominator) + ac * (vc * denominator);
		}
	}

	std::vector<Patch> ClipSurfaces(const Level& level, const LightLayout* light, const partition::Bounds& box,
		std::span<const ClipPlane> planes, const math::Vector3d& facing, double minFacing)
	{
		std::vector<Patch> patches;
		std::vector<Corner> polygon;
		ForEachTriangle(level, light, box,
			[&](const Corner& a, const Corner& b, const Corner& c, const math::Vector3d& normal, int page, int mapWidth, int pageWidth) {
				if (math::Dot(normal, facing) < minFacing)
					return;
				polygon = {a, b, c};
				Cut(polygon, planes);
				if (polygon.size() < 3)
					return;
				auto found = std::ranges::find(patches, page, &Patch::page);
				auto& patch = found != patches.end() ? *found : patches.emplace_back(Patch{page, {}, {}});
				float offset = static_cast<float>(mapWidth) / static_cast<float>(pageWidth);
				auto vertex = [&](const Corner& corner) {
					return PatchVertex{corner.position, {corner.lightmap[0], corner.lightmap[1]}, offset};
				};
				for (std::size_t k = 1; k + 1 < polygon.size(); ++k)
				{
					patch.vertices.push_back(vertex(polygon[0]));
					patch.vertices.push_back(vertex(polygon[k]));
					patch.vertices.push_back(vertex(polygon[k + 1]));
					patch.normals.push_back(normal.ToFloat());
				}
			});
		return patches;
	}

	std::optional<math::Vector3d> NearestSurfaceNormal(const Level& level, const math::Vector3d& point, double reach)
	{
		math::Vector3d extent{reach, reach, reach};
		std::optional<math::Vector3d> best;
		double nearest = reach * reach;
		ForEachTriangle(level, nullptr, {point - extent, point + extent},
			[&](const Corner& a, const Corner& b, const Corner& c, const math::Vector3d& normal, int, int, int) {
				if (math::LengthSqr(normal) == 0.0)
					return;
				double distance = math::LengthSqr(ClosestOnTriangle(point, a.position, b.position, c.position) - point);
				if (distance <= nearest)
				{
					nearest = distance;
					best = normal;
				}
			});
		return best;
	}
}
