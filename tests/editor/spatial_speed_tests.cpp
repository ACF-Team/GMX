#include "editor/pick.h"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdio>
#include <random>

// Times at the sizes maps get to. Run them with --gtest_also_run_disabled_tests

using namespace gmx::editor;
using gmx::math::Vector3d;
using hammermesh::MeshData;

namespace
{
	double Between(std::mt19937_64& engine, double low, double high) { return std::uniform_real_distribution(low, high)(engine); }

	/// The middle of a few runs, in milliseconds each
	template <class Fn>
	void Time(const char* what, int runs, Fn&& fn)
	{
		std::vector<double> times;
		for (int i = 0; i < runs; ++i)
		{
			const auto start = std::chrono::steady_clock::now();
			fn(i);
			times.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
		}
		std::ranges::sort(times);
		std::printf("%-44s %9.4f ms, at most %9.4f\n", what, times[times.size() / 2], times.back());
	}

	MeshData Ground(int side, bool shuffled)
	{
		std::vector<hammermesh::Double3> positions;
		for (int y = 0; y <= side; ++y)
		{
			for (int x = 0; x <= side; ++x)
				positions.push_back({x * 16.0, y * 16.0, 200.0 * std::sin(x * 0.02) * std::cos(y * 0.03)});
		}
		std::vector<std::uint32_t> first, size, corners, order(side * side);
		for (std::uint32_t i = 0; i < order.size(); ++i)
			order[i] = i;
		std::mt19937_64 engine(1);
		if (shuffled)
			std::ranges::shuffle(order, engine);
		for (auto cell : order)
		{
			const std::uint32_t v = cell / side * (side + 1) + cell % side;
			for (std::uint32_t corner : {v, v + side + 1, v + side + 2, v, v + side + 2, v + 1})
			{
				if (corners.size() % 3 == 0)
				{
					first.push_back(static_cast<std::uint32_t>(corners.size()));
					size.push_back(3);
				}
				corners.push_back(corner);
			}
		}
		MeshData mesh;
		mesh.positions.assign(positions);
		mesh.faceFirst.assign(first);
		mesh.faceSize.assign(size);
		mesh.cornerVerts.assign(corners);
		hammermesh::RebuildEdges(mesh);
		return mesh;
	}
}

TEST(EditorSpeed, DISABLED_MeshTree)
{
	for (const bool shuffled : {false, true})
	{
		auto mesh = Ground(1000, shuffled);
		std::printf("%u triangles%s\n", mesh.FaceCount(), shuffled ? ", shuffled" : "");
		Time("built", 9, [&](int) { MeshTree tree(mesh); });
		Time("built on one thread", 3, [&](int) { MeshTree tree(mesh, Threads::One); });
		auto tree = TreeOf(mesh);
		std::size_t bytes = 0;
		for (const auto& piece : tree->Boxes().Pieces())
			bytes += piece->nodes.size() * sizeof(piece->nodes[0]) + piece->items.size() * (sizeof(std::uint32_t) + 16);
		std::printf("%zu MB\n", bytes >> 20);
		std::mt19937_64 engine(2);
		std::size_t hits = 0;
		Time("10,000 rays", 9, [&](int) {
			for (int i = 0; i < 10000; ++i)
			{
				const Vector3d from{Between(engine, 0, 16000), Between(engine, 0, 16000), 3000}, to{Between(engine, 0, 16000), Between(engine, 0, 16000), 0};
				hits += tree->Cast({from, to - from}).has_value();
			}
		});
		std::size_t moved = 0;
		Time("a brush stroke, moving about 4,000 vertices", 50, [&](int i) {
			auto next = mesh;
			const Vector3d brush{4000.0 + 100 * i, 8000.0, 0};
			const auto vertices = tree->VerticesNear({brush.x, brush.y, 200.0 * std::sin(brush.x / 16 * 0.02) * std::cos(500 * 0.03)}, 580.0);
			moved += vertices.size();
			for (auto v : vertices)
				next.positions.Write(v).z += 5.0;
			tree = TreeOf(next);
			mesh = std::move(next);
		});
		std::printf("%zu moved each\n", moved / 50);
		auto last = mesh;
		const auto near = tree->VerticesNear({8000, 8000, 200.0 * std::sin(500 * 0.02) * std::cos(500 * 0.03)}, 580.0);
		for (auto v : near)
			last.positions.Write(v).z += 5.0;
		Time("only the tree of that", 50, [&](int) { EXPECT_TRUE(tree->Moved(last)); });
		for (std::uint32_t v = 0; v < last.VertexCount(); ++v)
			last.positions.Write(v).z += 1.0;
		Time("the tree with every vertex moved", 9, [&](int) { EXPECT_TRUE(tree->Moved(last)); });
		const Region half(Box{{0, 0, -1000}, {8000, 16000, 1000}}), some(Box{{5000, 5000, -1000}, {5500, 5500, 1000}});
		const Eye eye{{8000, -4000, 6000}};
		std::size_t found = 0;
		Time("the vertices in half of it", 9, [&](int) { found += tree->Vertices(half).size(); });
		Time("the faces in half of it", 9, [&](int) { found += tree->Faces(half).size(); });
		Time("the vertices in half of it that are seen", 3, [&](int) { found += tree->Vertices(half, {false, eye}).size(); });
		Time("the vertices in a small box", 9, [&](int) { found += tree->Vertices(some).size(); });
		Time("the vertices in a small box that are seen", 9, [&](int) { found += tree->Vertices(some, {false, eye}).size(); });
		EXPECT_GT(hits * found, 0u);
	}
}

TEST(EditorSpeed, DISABLED_SpatialIndex)
{
	// a map 10,000,000 units across: blocks of buildings and props in towns, 40,000 long roads, grounds under everything
	constexpr double Across = 5e6;
	std::mt19937_64 engine(3);
	std::vector<Id> ids;
	Document document;
	std::vector<MeshPtr> blocks;
	for (int i = 0; i < 100; ++i)
	{
		MeshData mesh;
		const Vector3d half{Between(engine, 8, 400), Between(engine, 8, 400), Between(engine, 8, 300)};
		for (int k = 0; k < 8; ++k)
			mesh.positions.push_back({k & 1 ? half.x : -half.x, k & 2 ? half.y : -half.y, k & 4 ? half.z : -half.z});
		for (std::uint32_t corner : {0, 2, 6, 4, 1, 5, 7, 3, 0, 4, 5, 1, 2, 3, 7, 6, 0, 1, 3, 2, 4, 6, 7, 5})
		{
			if (mesh.CornerCount() % 4 == 0)
			{
				mesh.faceFirst.push_back(mesh.CornerCount());
				mesh.faceSize.push_back(4);
			}
			mesh.cornerVerts.push_back(corner);
		}
		hammermesh::RebuildEdges(mesh);
		blocks.push_back(std::make_shared<const MeshData>(std::move(mesh)));
	}
	Table objects;
	auto put = [&](Object object) {
		object.id = {engine()};
		ids.push_back(object.id);
		objects.Put(std::make_shared<const Object>(std::move(object)));
	};
	Vector3d town;
	const auto light = std::make_shared<const Entity>(Entity{"light", {}, {}});
	for (int i = 0; i < 960000; ++i)
	{
		if (i % 5000 == 0)
			town = {Between(engine, -Across, Across), Between(engine, -Across, Across), 0};
		Object object;
		if (i % 4)
			object.shape = blocks[engine() % blocks.size()];
		else
			object.entity = light;
		object.placement.origin = town + Vector3d{Between(engine, -60000, 60000), Between(engine, -60000, 60000), Between(engine, 0, 500)};
		object.placement.angles.y = Between(engine, 0, 360);
		put(std::move(object));
	}
	for (int i = 0; i < 40000; ++i)
	{
		hammermesh::CurveData curve;
		const double angle = Between(engine, 0, 6.28), length = std::exp(Between(engine, std::log(2000.0), std::log(400000.0)));
		for (int k = 0; k < 20; ++k)
		{
			hammermesh::CurvePoint point{};
			point.position[0] = std::cos(angle) * length * (k / 19.0 - 0.5);
			point.position[1] = std::sin(angle) * length * (k / 19.0 - 0.5);
			curve.points.push_back(point);
		}
		curve.splines.push_back({0, 20, hammermesh::PolySpline, 0, 0, 1});
		Object object;
		object.shape = std::make_shared<const hammermesh::CurveData>(std::move(curve));
		object.placement.origin = {Between(engine, -Across, Across), Between(engine, -Across, Across), 300};
		put(std::move(object));
	}
	for (int i = 0; i < 4; ++i)
	{
		const std::vector<float> values(256 * 256, float(i));
		Heightmap ground;
		ground.grid = {256, 256, 256, 0};
		ground.result.push_back(std::make_shared<const HeightTile>(HeightTile::Of(0, 0, hammermesh::ChannelHeight, values)));
		Object object;
		object.shape = std::make_shared<const Heightmap>(std::move(ground));
		object.settings = std::make_shared<const Settings>(Settings{{"size", "10000000 10000000"}});
		put(std::move(object));
	}
	document = Document(objects);
	std::printf("%zu objects\n", document.Objects().Size());
	{
		SpatialIndex index;
		Time("built", 7, [&](int) { index.Build(document.Objects()); });
	}
	{
		SpatialIndex index({}, Threads::One);
		Time("built on one thread", 1, [&](int) { index.Build(document.Objects()); });
	}

	SpatialIndex index;
	index.Build(document.Objects());
	std::size_t found = 0;
	auto measure = [&] {
		// from over a town, down at it and across the map
		auto eye = [&] {
			const auto& at = document.Objects().Find(ids[engine() % 960000])->placement.origin;
			return at + Vector3d{Between(engine, -3000, 3000), Between(engine, -3000, 3000), 2000};
		};
		for (const double down : {-1.0, -0.05})
		{
			std::printf("looking %s\n", down < -0.5 ? "down" : "across the map");
			std::vector<Ray> rays;
			for (int i = 0; i < 1000; ++i)
				rays.push_back({eye(), {Between(engine, -1, 1), Between(engine, -1, 1), down}});
			Time("1,000 clicks", 5, [&](int) {
				for (const auto& ray : rays)
					found += Pick(document, index, ray).object != nullptr;
			});
			Time("a click", 1000, [&](int i) { found += Pick(document, index, rays[i]).object != nullptr; });
			Time("everything on a ray", 1000, [&](int i) { found += index.Along(rays[i]).size(); });
		}
		Time("nearest to a point", 1000, [&](int) { found += index.NearestTo(eye()).size(); });
		const auto at = eye();
		std::size_t in = 0;
		const Region town(Box{at - Vector3d{30000, 30000, 5000}, at + Vector3d{30000, 30000, 5000}});
		Time("a box around some of a town", 21, [&](int) { in = PickIn(document, index, town).size(); });
		std::printf("%zu in it\n", in);
		const Region half(Box{{-Across, -Across, -1e5}, {0, Across, 1e5}});
		Time("a box around half the map", 9, [&](int) { in = PickIn(document, index, half).size(); });
		std::printf("%zu in it\n", in);
	};
	measure();

	auto edit = [&](std::size_t first, std::size_t count, std::size_t step, const Vector3d& by) {
		Edit edit;
		for (std::size_t i = 0; i < count; ++i)
		{
			const auto& before = document.Objects().Find(ids[(first + i * step) % 960000]);
			auto after = std::make_shared<Object>(*before);
			after->placement.origin += by;
			edit.changes.push_back({before, after});
		}
		document.Do("Move", [&](auto& draft) {
			for (const auto& change : edit.changes)
				draft.Put(*change.after);
		});
		return edit;
	};
	for (const auto& [what, count, step] : {std::tuple{"moving 100,000 beside each other", 100000, 1}, {"moving 100,000 all over", 100000, 9},
			 {"moving 1,000 beside each other", 1000, 1}, {"moving 10", 10, 1}})
	{
		std::vector<Edit> edits;
		for (int i = 0; i < 9; ++i)
			edits.push_back(edit(200000, count, step, {500, 300, 0}));
		Time(what, 9, [&](int i) { index.Follow(edits[i]); });
	}
	std::printf("after those, ");
	measure();
	EXPECT_GT(found, 0u);
}
