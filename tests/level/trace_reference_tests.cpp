#include "gmx/level/level.h"
#include "gmx/level/level_trace.h"
#include "gmx/level/surface_patches.h"
#include "gmx/partition/spatial_grid.h"
#include "level/test_level.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>
#include <vector>

// Traces against a plain one that clips to every brush and triangle near the sweep with all their planes, on random maps

namespace
{
	using gmx::level::TraceResult;
	using gmx::math::Vector3d;

	/// How thick a triangle is behind its front
	constexpr double Slab = 16.0;

	struct Plane
	{
		Vector3d normal;
		double distance = 0.0;
	};

	struct Sweep
	{
		Vector3d start, delta, extents;
	};

	/// CM_ClipBoxToBrush (engine/cmodel.cpp)
	void Clip(const Sweep& sweep, const std::vector<Plane>& planes, std::uint32_t material, TraceResult& trace)
	{
		constexpr double Epsilon = 0.03125;
		const auto end = sweep.start + sweep.delta;
		const auto& extents = sweep.extents;
		const bool ray = extents == Vector3d{};
		double enter = -9999.0, leave = 1.0;
		const Plane* hit = nullptr;
		bool getOut = false, startOut = false;
		for (const auto& plane : planes)
		{
			double distance = plane.distance;
			if (!ray)
			{
				Vector3d offset{plane.normal.x < 0.0 ? extents.x : -extents.x, plane.normal.y < 0.0 ? extents.y : -extents.y,
					plane.normal.z < 0.0 ? extents.z : -extents.z};
				distance -= gmx::math::Dot(offset, plane.normal);
			}
			double d1 = gmx::math::Dot(sweep.start, plane.normal) - distance;
			double d2 = gmx::math::Dot(end, plane.normal) - distance;
			getOut = getOut || d2 > 0.0;
			startOut = startOut || d1 > 0.0;
			if (d1 > 0.0 && (d2 >= Epsilon || d2 >= d1))
				return;
			if (d1 <= 0.0 && d2 <= 0.0)
				continue;
			if (d1 > d2)
			{
				double fraction = std::max((d1 - Epsilon) / (d1 - d2), 0.0);
				if (fraction > enter)
				{
					enter = fraction;
					hit = &plane;
				}
			}
			else
				leave = std::min(leave, std::min((d1 + Epsilon) / (d1 - d2), 1.0));
		}
		if (!startOut)
		{
			trace.startSolid = true;
			trace.contents = gmxmap::ContentsSolid;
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
		if (hit && enter < leave && enter < trace.fraction)
		{
			trace.fraction = enter;
			trace.normal = hit->normal;
			trace.distance = hit->distance;
			trace.contents = gmxmap::ContentsSolid;
			trace.material = material;
		}
	}

	/// A triangle as a slab behind its front, with the bevels a box needs. None for one without an area
	std::vector<Plane> SlabPlanes(const std::array<Vector3d, 3>& front, const Vector3d& facing, bool ray)
	{
		constexpr std::size_t Most = 20;
		std::vector<Plane> planes;
		auto normal = gmx::math::Cross(front[1] - front[0], front[2] - front[0]);
		double length = gmx::math::Length(normal);
		if (!(length > 0.0))
			return planes;
		normal = normal / length;
		if (gmx::math::Dot(normal, facing) < 0.0)
			normal = -normal;
		auto has = [&](const Vector3d& n) {
			return std::ranges::any_of(planes, [&](const Plane& plane) { return gmx::math::Dot(plane.normal, n) > 0.9999; });
		};
		planes.push_back({normal, gmx::math::Dot(normal, front[0])});
		planes.push_back({-normal, -gmx::math::Dot(normal, front[0]) + Slab});
		for (std::size_t e = 0; e < 3; ++e)
		{
			auto side = gmx::math::Cross(front[(e + 1) % 3] - front[e], normal);
			double size = gmx::math::Length(side);
			if (!(size > 0.0))
				continue;
			side = side / size;
			if (gmx::math::Dot(side, front[(e + 2) % 3] - front[e]) > 0.0)
				side = -side;
			if (!has(side))
				planes.push_back({side, gmx::math::Dot(side, front[e])});
		}
		if (ray)
			return planes;
		auto back = normal * Slab;
		const std::array corners{front[0], front[1], front[2], front[0] - back, front[1] - back, front[2] - back};
		for (std::size_t axis = 0; axis < 3; ++axis)
		{
			for (double sign : {-1.0, 1.0})
			{
				Vector3d axial{};
				axial[axis] = sign;
				if (has(axial))
					continue;
				double farthest = -1e300;
				for (const auto& corner : corners)
					farthest = std::max(farthest, gmx::math::Dot(axial, corner));
				planes.push_back({axial, farthest});
			}
		}
		for (std::size_t e = 0; e < 3; ++e)
		{
			auto edge = front[(e + 1) % 3] - front[e];
			for (std::size_t axis = 0; axis < 3; ++axis)
			{
				for (double sign : {-1.0, 1.0})
				{
					Vector3d unit{};
					unit[axis] = sign;
					auto bevel = gmx::math::Cross(edge, unit);
					double size = gmx::math::Length(bevel);
					if (planes.size() == Most || size < 1e-6 * (1.0 + gmx::math::Length(edge)))
						continue;
					bevel = bevel / size;
					double distance = gmx::math::Dot(bevel, front[e]);
					if (!has(bevel) && std::ranges::all_of(corners, [&](const Vector3d& corner) { return gmx::math::Dot(bevel, corner) - distance <= 0.1; }))
						planes.push_back({bevel, distance});
				}
			}
		}
		return planes;
	}

	/// What a tile's brushes and triangles touching the region make of the sweep
	void PlainTrace(const gmx::level::Level& level, const Sweep& sweep, const gmx::partition::Bounds& region, TraceResult& trace)
	{
		const auto& tile = level.tiles[0];
		const auto corner = level.Corner(tile);
		for (std::uint32_t p = 0; p < tile.pieceCount && !trace.allSolid; ++p)
		{
			const auto index = level.pieces[tile.pieceFirst + p].hull;
			const auto& hull = level.hulls[index];
			if (!gmx::partition::Overlaps({level.hullBounds[index].min + corner, level.hullBounds[index].max + corner}, region))
				continue;
			std::vector<Plane> planes;
			for (std::uint32_t k = 0; k < hull.planeCount; ++k)
			{
				const auto& in = level.hullData.planes[hull.planeFirst + k];
				Vector3d normal{in.normal[0], in.normal[1], in.normal[2]};
				planes.push_back({normal, in.distance + gmx::math::Dot(normal, corner)});
			}
			Clip(sweep, planes, 0, trace);
		}
		for (std::uint32_t m = 0; m < tile.meshCount; ++m)
		{
			const auto& mesh = level.meshes[tile.meshFirst + m];
			for (std::uint32_t t = 0; t + 2 < mesh.indexCount && !trace.allSolid; t += 3)
			{
				std::array<Vector3d, 3> front;
				Vector3d facing{};
				gmx::partition::Bounds box{{1e300, 1e300, 1e300}, {-1e300, -1e300, -1e300}};
				for (std::uint32_t k = 0; k < 3; ++k)
				{
					const auto& v = level.shapeVertices[mesh.vertexFirst + level.indices[mesh.indexFirst + t + k]];
					front[k] = corner + Vector3d{v.position[0], v.position[1], v.position[2]};
					float x = 0, y = 0, z = 0;
					gmxmap::UnpackNormal(v.normal, x, y, z);
					facing += Vector3d{x, y, z};
					for (std::size_t axis = 0; axis < 3; ++axis)
					{
						box.min[axis] = std::min(box.min[axis], front[k][axis] - Slab);
						box.max[axis] = std::max(box.max[axis], front[k][axis] + Slab);
					}
				}
				// a sliver's sides needn't close it: only its box keeps it where it is
				if (!gmx::partition::Overlaps(box, region))
					continue;
				if (const auto planes = SlabPlanes(front, facing, sweep.extents == Vector3d{}); !planes.empty())
					Clip(sweep, planes, mesh.material, trace);
			}
		}
	}

	/// A piece of the sweep after another, as Trace goes along it
	TraceResult PlainTrace(const gmx::level::Level& level, const Sweep& sweep)
	{
		TraceResult trace;
		double enter = 0.0, leave = 0.0;
		if (!gmx::level::SweepWithin(level, sweep.start, sweep.delta, sweep.extents, enter, leave))
			return trace;
		const int pieces = gmx::level::PiecesOf(level, sweep.delta, enter, leave, sweep.extents);
		const auto end = sweep.start + sweep.delta;
		for (int k = 0; k < pieces && !trace.allSolid; ++k)
		{
			const double from = enter + (leave - enter) * k / pieces, to = enter + (leave - enter) * (k + 1) / pieces;
			const auto a = sweep.start + sweep.delta * from, b = sweep.start + sweep.delta * to;
			gmx::partition::Bounds region;
			for (std::size_t axis = 0; axis < 3; ++axis)
			{
				const double reach = sweep.extents[axis] + 1.0;
				region.min[axis] = std::max(std::min(a[axis], b[axis]), std::min(sweep.start[axis], end[axis])) - reach;
				region.max[axis] = std::min(std::max(a[axis], b[axis]), std::max(sweep.start[axis], end[axis])) + reach;
			}
			PlainTrace(level, sweep, region, trace);
			if (trace.fraction <= to)
				break;
		}
		return trace;
	}

	bool Same(double a, double b)
	{
		return std::bit_cast<std::uint64_t>(a) == std::bit_cast<std::uint64_t>(b);
	}
	bool Same(const Vector3d& a, const Vector3d& b)
	{
		return Same(a.x, b.x) && Same(a.y, b.y) && Same(a.z, b.z);
	}

	class Random
	{
	public:
		explicit Random(std::uint64_t seed) : random_(seed) {}
		double In(double low, double high) { return std::uniform_real_distribution<double>(low, high)(random_); }
		/// As likely to be 0.001 as 1000
		double Spread(double low, double high) { return std::exp(In(std::log(low), std::log(high))); }
		int Below(int count) { return static_cast<int>(random_() % static_cast<std::uint64_t>(count)); }
		Vector3d Direction()
		{
			for (;;)
			{
				Vector3d d{In(-1, 1), In(-1, 1), In(-1, 1)};
				if (double length = gmx::math::Length(d); length > 0.1 && length < 1.0)
					return d / length;
			}
		}

	private:
		std::mt19937_64 random_;
	};

	constexpr double Room = 3000.0;

	/// Kinds of triangles: plain ones, slivers, some without an area, tiny, huge, needles, and a flat grid of them side by side
	std::array<Vector3d, 3> RandomTriangle(Random& random, int kind, int number)
	{
		Vector3d a{random.In(0, Room), random.In(0, Room), random.In(0, Room)};
		auto u = random.Direction(), v = random.Direction();
		switch (kind)
		{
		case 0: return {a, a + u * random.In(20, 300), a + v * random.In(20, 300)};
		case 1: return {a, a + u * 300.0, a + u * random.In(-50, 350) + v * random.Spread(1e-5, 10)};
		case 2: return random.Below(2) ? std::array{a, a, a + u * 100.0} : std::array{a, a + Vector3d{128, 0, 0}, a + Vector3d{64, 0, 0}};
		case 3: return {a, a + u * random.Spread(0.01, 2), a + v * random.Spread(0.01, 2)};
		case 4: return {a, a + u * random.In(2000, 6000), a + v * random.In(2000, 6000)};
		case 5: return {a, a + u * random.Spread(500, 3000), a + v * random.Spread(0.01, 5)};
		default:
		{
			double x = 1000.0 + number / 2 % 8 * 64.0, y = 1000.0 + number / 16 * 64.0;
			if (number % 2)
				return {Vector3d{x, y, 512}, {x + 64, y, 512}, {x + 64, y + 64, 512}};
			return {Vector3d{x, y, 512}, {x + 64, y + 64, 512}, {x, y + 64, 512}};
		}
		}
	}

	gmxmap::Map RandomMap(Random& random, const std::array<std::int32_t, 3>& index)
	{
		auto map = gmx::level::test::MakeMap();
		std::vector<gmxmap::Vertex> vertices;
		std::vector<std::uint32_t> indices;
		std::vector<gmxmap::Mesh> meshes;
		for (std::uint32_t m = 0; m < 5; ++m)
		{
			gmxmap::Mesh mesh{};
			mesh.vertexFirst = static_cast<std::uint32_t>(vertices.size());
			mesh.indexFirst = static_cast<std::uint32_t>(indices.size());
			mesh.flags = gmxmap::MeshCollides;
			const int triangles = 1 + random.Below(90);
			for (int t = 0; t < triangles; ++t)
			{
				const auto triangle = RandomTriangle(random, m == 4 ? 6 : random.Below(6), t);
				auto facing = gmx::math::Cross(triangle[1] - triangle[0], triangle[2] - triangle[0]);
				double length = gmx::math::Length(facing);
				// mostly its own way, sometimes along it, where it's anyone's guess
				if (!(length > 0.0) || random.Below(8) == 0)
					facing = random.Below(2) ? random.Direction() : triangle[1] - triangle[0];
				length = gmx::math::Length(facing);
				facing = length > 0.0 ? facing / length : Vector3d{0, 0, 1};
				if (m == 4 && facing.z < 0.0)
					facing = -facing;
				auto normal = gmxmap::PackNormal(static_cast<float>(facing.x), static_cast<float>(facing.y), static_cast<float>(facing.z));
				for (const auto& p : triangle)
				{
					indices.push_back(static_cast<std::uint32_t>(vertices.size()) - mesh.vertexFirst);
					vertices.push_back({{static_cast<float>(p.x), static_cast<float>(p.y), static_cast<float>(p.z)}, normal});
				}
			}
			mesh.vertexCount = static_cast<std::uint32_t>(vertices.size()) - mesh.vertexFirst;
			mesh.indexCount = static_cast<std::uint32_t>(indices.size()) - mesh.indexFirst;
			meshes.push_back(mesh);
		}

		// boxes turned about z
		gmxmap::HullData data;
		std::vector<gmxmap::Hull> hulls;
		std::vector<gmxmap::Piece> pieces;
		for (std::uint32_t h = 0; h < 12; ++h)
		{
			const Vector3d centre{random.In(0, Room), random.In(0, Room), random.In(0, Room)}, half{random.In(1, 200), random.In(1, 200), random.In(1, 200)};
			const double turn = random.Below(3) ? random.In(0, 3) : 0.0, c = std::cos(turn), s = std::sin(turn);
			gmxmap::Hull hull{static_cast<std::uint32_t>(data.vertices.size()), 8, static_cast<std::uint32_t>(data.planes.size()), 6, gmxmap::ContentsSolid, 0};
			for (int corner = 0; corner < 8; ++corner)
			{
				double x = corner & 1 ? half.x : -half.x, y = corner & 2 ? half.y : -half.y, z = corner & 4 ? half.z : -half.z;
				data.vertices.push_back({{static_cast<float>(centre.x + x * c - y * s), static_cast<float>(centre.y + x * s + y * c), static_cast<float>(centre.z + z)}});
			}
			for (const auto& [normal, size] : {std::pair{Vector3d{c, s, 0}, half.x}, std::pair{Vector3d{-s, c, 0}, half.y}, std::pair{Vector3d{0, 0, 1}, half.z}})
			{
				for (double sign : {1.0, -1.0})
				{
					const auto n = normal * sign;
					data.planes.push_back({{static_cast<float>(n.x), static_cast<float>(n.y), static_cast<float>(n.z)},
						static_cast<float>(gmx::math::Dot(n, centre) + size), 0});
				}
			}
			hulls.push_back(hull);
			pieces.push_back({h, gmxmap::NoIndex});
		}

		gmxmap::Tile tile{};
		for (int axis = 0; axis < 3; ++axis)
		{
			tile.index[axis] = index[static_cast<std::size_t>(axis)];
			tile.boundsMin[axis] = -6500.0f;
			tile.boundsMax[axis] = 9500.0f;
		}
		tile.meshCount = static_cast<std::uint32_t>(meshes.size());
		tile.pieceCount = static_cast<std::uint32_t>(pieces.size());
		tile.lodNode = gmxmap::NoIndex;
		gmxmap::World world{};
		world.tileSize = 8192.0;
		world.tileCount = 1;
		map.lumps[gmxmap::VerticesLump].data = gmxmap::BytesOf(vertices);
		map.lumps[gmxmap::IndicesLump].data = gmxmap::BytesOf(indices);
		map.lumps[gmxmap::MeshesLump].data = gmxmap::BytesOf(meshes);
		map.lumps[gmxmap::HullDataLump].data = gmxmap::WriteHullData(data);
		map.lumps[gmxmap::HullsLump].data = gmxmap::BytesOf(hulls);
		map.lumps[gmxmap::PiecesLump].data = gmxmap::BytesOf(pieces);
		map.lumps[gmxmap::TilesLump].data = gmxmap::BytesOf(std::vector<gmxmap::Tile>{tile});
		map.lumps[gmxmap::WorldLump].data = gmxmap::BytesOf(std::vector<gmxmap::World>{world});
		for (auto lump : {gmxmap::HeightmapsLump, gmxmap::HeightmapChunksLump, gmxmap::SeasLump})
			map.lumps[lump].data.clear();
		return map;
	}

	/// Aimed at a triangle more often than not: past its edges, along its surface, off its corners
	Sweep RandomSweep(Random& random, const gmx::level::Level& level)
	{
		const auto corner = level.Corner(level.tiles[0]);
		const auto& mesh = level.meshes[static_cast<std::size_t>(random.Below(static_cast<int>(level.meshes.size())))];
		const auto first = static_cast<std::uint32_t>(random.Below(static_cast<int>(mesh.indexCount / 3))) * 3;
		std::array<Vector3d, 3> p;
		for (std::uint32_t k = 0; k < 3; ++k)
		{
			const auto& v = level.shapeVertices[mesh.vertexFirst + level.indices[mesh.indexFirst + first + k]];
			p[k] = corner + Vector3d{v.position[0], v.position[1], v.position[2]};
		}
		double s = random.In(-0.2, 1.2), t = random.In(-0.2, 1.2 - s);
		auto at = random.Below(6) ? p[0] + (p[1] - p[0]) * s + (p[2] - p[0]) * t : p[static_cast<std::size_t>(random.Below(3))];
		auto normal = gmx::math::Cross(p[1] - p[0], p[2] - p[0]);
		double length = gmx::math::Length(normal);
		normal = length > 0.0 ? normal / length : random.Direction();

		Sweep sweep;
		auto along = random.Direction();
		switch (random.Below(5))
		{
		case 0: along = normal * (random.Below(2) ? 1.0 : -1.0); break;
		case 1: along = p[1] - p[0]; break;
		case 2: along = along - normal * gmx::math::Dot(along, normal); break;
		case 3: along = {0, 0, -1}; break;
		default: break;
		}
		length = gmx::math::Length(along);
		along = length > 1e-9 ? along / length : Vector3d{1, 0, 0};
		constexpr std::array lengths{0.0, 0.01, 1.0, 30.0, 600.0, 4000.0, 7000.0, 30000.0, 1e7};
		double reach = lengths[static_cast<std::size_t>(random.Below(static_cast<int>(lengths.size())))];
		at += normal * (random.Below(4) ? random.In(-24, 24) : random.In(-0.2, 0.2));
		sweep.start = at - along * reach * random.In(0, 1.2);
		sweep.delta = along * reach;
		switch (random.Below(5))
		{
		case 0: sweep.extents = {16, 16, 36}; break;
		case 1: sweep.extents = {random.Spread(0.01, 300), random.Spread(0.01, 300), random.Spread(0.01, 300)}; break;
		case 2: sweep.extents = {0, 0, random.In(1, 50)}; break;
		default: break;
		}
		return sweep;
	}

	int Seeds()
	{
		std::string count;
#ifdef _WIN32
		char* value = nullptr;
		std::size_t length = 0;
		if (_dupenv_s(&value, &length, "GMX_TRACE_SEEDS") == 0 && value)
			count = value;
		std::free(value);
#else
		if (const char* value = std::getenv("GMX_TRACE_SEEDS"))
			count = value;
#endif
		return count.empty() ? 6 : std::atoi(count.c_str());
	}
}

// GMX_TRACE_SEEDS: how many maps, for a longer run
TEST(LevelTrace, SameAsAPlainTraceOnRandomMaps)
{
	// where the tile is: at the origin, some way out, and 2^33 out
	constexpr std::array<std::array<std::int32_t, 3>, 3> places{{{0, 0, 0}, {37, -12, 3}, {1048575, -1048576, 5000}}};
	int hits = 0, solids = 0, misses = 0, wrong = 0;
	for (int seed = 0; seed < Seeds(); ++seed)
	{
		Random random(static_cast<std::uint64_t>(seed) + 1);
		auto loaded = gmx::level::Level::Load("test", RandomMap(random, places[static_cast<std::size_t>(seed) % places.size()]));
		ASSERT_TRUE(loaded.has_value()) << (loaded ? "" : loaded.error());
		const auto& level = **loaded;
		for (int i = 0; i < 1500; ++i)
		{
			const auto sweep = RandomSweep(random, level);
			const auto plain = PlainTrace(level, sweep);
			const auto trace = gmx::level::Trace(level, sweep.start, sweep.delta, sweep.extents, gmxmap::ContentsSolid);
			(plain.startSolid ? solids : plain.fraction < 1.0 ? hits : misses)++;
			const bool same = trace.startSolid == plain.startSolid && trace.allSolid == plain.allSolid && Same(trace.fraction, plain.fraction) &&
				Same(trace.fractionLeftSolid, plain.fractionLeftSolid) && trace.contents == plain.contents && Same(trace.normal, plain.normal) &&
				Same(trace.distance, plain.distance) && trace.material == plain.material;
			if (!same && ++wrong <= 5)
				ADD_FAILURE() << "map " << seed << " sweep " << i << ": fraction " << trace.fraction << " for " << plain.fraction << ", start solid "
							  << trace.startSolid << " for " << plain.startSolid << ", from " << sweep.start.x << " " << sweep.start.y << " " << sweep.start.z
							  << " by " << sweep.delta.x << " " << sweep.delta.y << " " << sweep.delta.z << ", extents " << sweep.extents.x << " "
							  << sweep.extents.y << " " << sweep.extents.z;
		}
	}
	EXPECT_EQ(wrong, 0);
	EXPECT_GT(hits, 500);
	EXPECT_GT(solids, 500);
	EXPECT_GT(misses, 500);
	std::printf("%d hits, %d start solid, %d misses\n", hits, solids, misses);
}

// Shadows and decals take the surfaces near them, found by their boxes: against looking at every triangle
TEST(SurfacePatches, SameAsAPlainSearchOnRandomMaps)
{
	constexpr std::array<std::array<std::int32_t, 3>, 3> places{{{0, 0, 0}, {37, -12, 3}, {1048575, -1048576, 5000}}};
	std::size_t found = 0;
	int empty = 0;
	for (int seed = 0; seed < Seeds(); ++seed)
	{
		Random random(static_cast<std::uint64_t>(seed) + 1);
		auto loaded = gmx::level::Level::Load("test", RandomMap(random, places[static_cast<std::size_t>(seed) % places.size()]));
		ASSERT_TRUE(loaded.has_value()) << (loaded ? "" : loaded.error());
		const auto& level = **loaded;
		const auto& tile = level.tiles[0];
		const auto corner = level.Corner(tile);
		for (int i = 0; i < 400; ++i)
		{
			const auto middle = corner + Vector3d{random.In(-Room, 2 * Room), random.In(-Room, 2 * Room), random.In(-Room, 2 * Room)};
			const Vector3d half{random.In(0, 1) * random.In(0, 600), random.In(0, 1) * random.In(0, 600), random.In(0, 1) * random.In(0, 600)};
			const gmx::partition::Bounds box{middle - half, middle + half};
			std::vector<Vector3d> plain;
			for (std::uint32_t m = 0; m < tile.meshCount; ++m)
			{
				const auto& mesh = level.meshes[tile.meshFirst + m];
				if (mesh.flags & gmxmap::MeshTranslucent)
					continue;
				for (std::uint32_t t = 0; t + 2 < mesh.indexCount; t += 3)
				{
					std::array<Vector3d, 3> triangle;
					gmx::partition::Bounds bounds{{1e300, 1e300, 1e300}, {-1e300, -1e300, -1e300}};
					for (std::uint32_t k = 0; k < 3; ++k)
					{
						const auto& v = level.shapeVertices[mesh.vertexFirst + level.indices[mesh.indexFirst + t + k]];
						triangle[k] = corner + Vector3d{v.position[0], v.position[1], v.position[2]};
						for (std::size_t axis = 0; axis < 3; ++axis)
						{
							bounds.min[axis] = std::min(bounds.min[axis], triangle[k][axis]);
							bounds.max[axis] = std::max(bounds.max[axis], triangle[k][axis]);
						}
					}
					if (gmx::partition::Overlaps(bounds, box))
						plain.insert(plain.end(), triangle.begin(), triangle.end());
				}
			}
			// not cut, and whichever way they face
			std::vector<Vector3d> ours;
			for (const auto& patch : gmx::level::ClipSurfaces(level, {}, box, {}, {0, 0, 1}, -2.0))
			{
				for (const auto& vertex : patch.vertices)
					ours.push_back(vertex.position);
			}
			ASSERT_TRUE(ours == plain) << "map " << seed << " box " << i << ": " << ours.size() / 3 << " triangles for " << plain.size() / 3;
			found += plain.size() / 3;
			empty += plain.empty();
		}
	}
	EXPECT_GT(found, 1000u);
	EXPECT_GT(empty, 50);
}
