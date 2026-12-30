#include "gmx/level/surface_patches.h"

#include <algorithm>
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
				if (std::max(std::max(a[axis], b[axis]), c[axis]) < box.min[axis] || std::min(std::min(a[axis], b[axis]), c[axis]) > box.max[axis])
					return false;
			}
			return true;
		}

		/// A triangle soup's triangles reaching into the box, by their first index. position(i) is where the i-th index's vertex
		/// is, from corner. runs and parts are its boxes (triangle_boxes.h), null without
		template <class PositionAt, class Fn>
		void ForEachSoupTriangle(const partition::Bounds& box, const math::Vector3d& corner, std::uint32_t indexCount, const TriangleBox* runs,
			const TriangleBox* parts, PositionAt&& position, Fn&& fn)
		{
			// the box from the corner in floats, a little bigger
			float low[3], high[3];
			for (std::size_t axis = 0; axis < 3; ++axis)
			{
				low[axis] = static_cast<float>(box.min[axis] - corner[axis]) - 1.0f;
				high[axis] = static_cast<float>(box.max[axis] - corner[axis]) + 1.0f;
			}
			auto outside = [&](const TriangleBox& b) {
				return b.max[0] < low[0] || b.max[1] < low[1] || b.max[2] < low[2] || b.min[0] > high[0] || b.min[1] > high[1] || b.min[2] > high[2];
			};
			auto at = [&](std::uint32_t i) {
				const auto* p = position(i);
				return corner + math::Vector3d{p[0], p[1], p[2]};
			};
			// a part at a time, the runs in between
			const std::uint32_t triangles = indexCount / 3;
			for (std::uint32_t first = 0; first < triangles; first += TrianglesPerPart)
			{
				if (runs && first % TrianglesPerRun == 0 && outside(runs[first / TrianglesPerRun]))
				{
					first += TrianglesPerRun - TrianglesPerPart;
					continue;
				}
				if (parts && outside(parts[first / TrianglesPerPart]))
					continue;
				const std::uint32_t end = std::min(triangles, first + TrianglesPerPart);
				for (std::uint32_t t = first; t < end; ++t)
				{
					const math::Vector3d a = at(t * 3), b = at(t * 3 + 1), c = at(t * 3 + 2);
					if (Overlaps(box, a, b, c))
						fn(t * 3, a, b, c);
				}
			}
		}

		/// A mesh's triangles reaching into the box, by their first index, in the mesh's order
		void MeshTrianglesNear(const Level& level, std::uint32_t meshIndex, const partition::Bounds& box, const math::Vector3d& corner,
			std::vector<std::uint32_t>& found)
		{
			found.clear();
			const auto& mesh = level.meshes[meshIndex];
			// the box from the corner in floats, a little bigger
			float low[3], high[3];
			for (std::size_t axis = 0; axis < 3; ++axis)
			{
				low[axis] = static_cast<float>(box.min[axis] - corner[axis]) - 1.0f;
				high[axis] = static_cast<float>(box.max[axis] - corner[axis]) + 1.0f;
			}
			auto outside = [&](const Level::MeshBvhNode& node) {
				return node.max[0] < low[0] || node.max[1] < low[1] || node.max[2] < low[2] || node.min[0] > high[0] || node.min[1] > high[1] ||
					node.min[2] > high[2];
			};
			auto at = [&](std::uint32_t i) {
				const auto& p = level.shapeVertices[mesh.vertexFirst + level.indices[mesh.indexFirst + i]].position;
				return corner + math::Vector3d{p[0], p[1], p[2]};
			};
			thread_local std::vector<std::uint32_t> nodes;
			nodes.clear();
			for (auto root : {level.meshBvhRoots[meshIndex], level.meshSliverBvhRoots[meshIndex]})
			{
				if (root != gmxmap::NoIndex)
					nodes.push_back(root);
			}
			while (!nodes.empty())
			{
				const auto index = nodes.back();
				nodes.pop_back();
				const auto& node = level.meshBvhNodes[index];
				if (outside(node))
					continue;
				if (node.count == 0)
				{
					nodes.push_back(node.first);
					nodes.push_back(index + 1);
					continue;
				}
				for (auto k = node.first; k < node.first + node.count; ++k)
				{
					const auto first = level.meshBvhTriangles[k] * 3;
					if (Overlaps(box, at(first), at(first + 1), at(first + 2)))
						found.push_back(first);
				}
			}
			std::ranges::sort(found);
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
					// which ones first, by what traces have of it: the rest is packed
					thread_local std::vector<std::uint32_t> reaching;
					MeshTrianglesNear(level, meshIndex, box, corner, reaching);
					if (reaching.empty())
						continue;
					auto add = [&](const Corner& a, const Corner& b, const Corner& c) {
						fn(a, b, c, FrontOf(a.position, b.position, c.position), place.page, place.mapWidth, width);
					};
					if (place.page < 0)
					{
						auto at = [&](std::uint32_t index) {
							const auto& p = level.shapeVertices[mesh.vertexFirst + level.indices[mesh.indexFirst + index]].position;
							return Corner{corner + math::Vector3d{p[0], p[1], p[2]}};
						};
						for (const auto i : reaching)
							add(at(i), at(i + 1), at(i + 2));
						continue;
					}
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
					for (const auto i : reaching)
						add(at(i), at(i + 1), at(i + 2));
				}
			});

			// the sweeps' cells, each triangle lit by the ground under its middle
			level.sweeps.ForEachCellTouching(box, [&](std::uint32_t cell) {
				auto built = level.sweeps.Built(cell);
				std::uint32_t under = gmxmap::NoIndex;
				for (std::size_t p = 0; p < built->parts.size(); ++p)
				{
					const auto& part = built->parts[p];
					if (part.material < level.materials.size() && (level.materials[part.material].flags & gmxmap::MaterialTranslucent))
						continue;
					const auto* boxes = p < built->boxes.size() && !built->boxes[p].runs.empty() ? &built->boxes[p] : nullptr;
					auto add = [&](std::uint32_t, const math::Vector3d& a, const math::Vector3d& b, const math::Vector3d& c) {
						Corner corners[3];
						corners[0].position = a;
						corners[1].position = b;
						corners[2].position = c;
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
					};
					ForEachSoupTriangle(
						box, built->corner, static_cast<std::uint32_t>(part.indices.size()), boxes ? boxes->runs.data() : nullptr,
						boxes ? boxes->parts.data() : nullptr, [&](std::uint32_t i) { return built->vertices[part.indices[i]].position; }, add);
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
