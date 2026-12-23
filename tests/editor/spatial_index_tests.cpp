#include "editor/pick.h"
#include "editor/spatial_index.h"

#include "gmx/math/transform.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <random>

using namespace gmx::editor;
using gmx::math::Vector3d;
using hammermesh::MeshData;

namespace
{
	class Random
	{
	public:
		explicit Random(unsigned seed) : engine_(seed) {}

		double Between(double low, double high) { return std::uniform_real_distribution(low, high)(engine_); }
		int Below(int count) { return std::uniform_int_distribution(0, count - 1)(engine_); }
		Vector3d In(double size) { return {Between(-size, size), Between(-size, size), Between(-size, size)}; }
		// the same each run
		Id Next() { return {std::uniform_int_distribution<std::uint64_t>(1)(engine_)}; }

	private:
		std::mt19937_64 engine_;
	};

	MeshPtr Block(const Vector3d& half)
	{
		MeshData mesh;
		for (int i = 0; i < 8; ++i)
			mesh.positions.push_back({i & 1 ? half.x : -half.x, i & 2 ? half.y : -half.y, i & 4 ? half.z : -half.z});
		for (const auto& side : {std::array{0, 2, 6, 4}, {1, 5, 7, 3}, {0, 4, 5, 1}, {2, 3, 7, 6}, {0, 1, 3, 2}, {4, 6, 7, 5}})
		{
			mesh.faceFirst.push_back(mesh.CornerCount());
			mesh.faceSize.push_back(4);
			for (int corner : side)
				mesh.cornerVerts.push_back(corner);
		}
		hammermesh::RebuildEdges(mesh);
		return std::make_shared<const MeshData>(std::move(mesh));
	}

	CurvePtr Road(Random& random, double length)
	{
		hammermesh::CurveData curve;
		const auto way = gmx::math::Normalized(Vector3d{random.Between(-1, 1), random.Between(-1, 1), 0.0});
		constexpr int Points = 8;
		for (int i = 0; i < Points; ++i)
		{
			hammermesh::CurvePoint point{};
			const auto at = way * (length * (i / (Points - 1.0) - 0.5));
			for (int k = 0; k < 3; ++k)
			{
				point.position[k] = at[k];
				point.handles[0][k] = at[k] - way[k] * length / 24.0;
				point.handles[1][k] = at[k] + way[k] * length / 24.0;
			}
			curve.points.push_back(point);
		}
		curve.splines.push_back({0, Points, hammermesh::BezierSpline, 0, 0, 8});
		return std::make_shared<const Curve>(std::move(curve));
	}

	Object Ground(Random& random, double size)
	{
		constexpr std::uint32_t Points = 100, TilePoints = 32;
		Heightmap ground;
		ground.grid = {Points, Points, TilePoints, 0};
		for (std::uint32_t y = 0; y < 4; ++y)
		{
			for (std::uint32_t x = 0; x < 4; ++x)
			{
				// one is left out, flat
				if (x == 2 && y == 1)
					continue;
				std::vector<float> values;
				std::uint32_t width, height;
				hammermesh::TileSize(ground.grid, x, y, width, height);
				for (std::uint32_t i = 0; i < width * height; ++i)
					values.push_back(static_cast<float>(random.Between(-50, 50)));
				ground.result.push_back(std::make_shared<const HeightTile>(HeightTile::Of(x, y, hammermesh::ChannelHeight, values)));
				if (x == 1 && y == 1)
				{
					std::ranges::fill(values, 1.0f);
					ground.result.push_back(std::make_shared<const HeightTile>(HeightTile::Of(x, y, hammermesh::ChannelHoles, values)));
				}
			}
		}
		Object object;
		object.shape = std::make_shared<const Heightmap>(std::move(ground));
		object.settings = std::make_shared<const Settings>(Settings{{"size", std::to_string(size) + " " + std::to_string(size)}});
		return object;
	}

	Placement Anywhere(Random& random, const Vector3d& origin, double size)
	{
		Placement placement;
		placement.origin = origin + random.In(size);
		if (random.Below(3))
			placement.angles = random.In(360);
		if (random.Below(3) == 0)
			placement.scale = {random.Between(0.2, 3), random.Between(-3, 3), random.Between(0.2, 3)};
		return placement;
	}

	Object Anything(Random& random, const Vector3d& origin, double size)
	{
		Object object;
		object.id = random.Next();
		object.placement = Anywhere(random, origin, size);
		const int kind = random.Below(20);
		if (kind < 12)
			object.shape = Block({random.Between(1, 60), random.Between(1, 60), random.Between(0, 60)});
		else if (kind < 15)
			object.shape = Road(random, random.Between(100, size));
		else if (kind < 16)
		{
			hammermesh::MeshFoliage plants;
			for (int i = 0; i < 300; ++i)
				plants.points.push_back({{float(random.Between(-300, 300)), float(random.Between(-300, 300)), float(random.Between(-10, 10))}, float(random.Between(10, 60)), 0, 0});
			object.shape = std::make_shared<const hammermesh::MeshFoliage>(std::move(plants));
		}
		else if (kind < 17)
		{
			hammermesh::MeshInstancing copies;
			for (int i = 0; i < 40; ++i)
			{
				const auto at = random.In(200), angles = random.In(180);
				copies.instances.push_back({{at.x, at.y, at.z}, {float(angles.x), float(angles.y), float(angles.z)}, float(random.Between(0.5, 2))});
			}
			object.shape = std::make_shared<const hammermesh::MeshInstancing>(std::move(copies));
		}
		else if (kind < 18)
		{
			Buildings buildings;
			for (int i = 0; i < 5; ++i)
			{
				buildings.outlines.faceFirst.push_back(buildings.outlines.CornerCount());
				buildings.outlines.faceSize.push_back(4);
				const auto at = random.In(200);
				for (auto [x, y] : {std::pair{0, 0}, {0, 50}, {70, 50}, {70, 0}})
				{
					buildings.outlines.cornerVerts.push_back(buildings.outlines.VertexCount());
					buildings.outlines.positions.push_back({at.x + x, at.y + y, 0});
				}
				buildings.values.faces.push_back({float(random.Between(20, 100)), 0, 0, 0, 0});
			}
			object.shape = std::make_shared<const Buildings>(std::move(buildings));
		}
		else if (kind < 19)
			object.entity = std::make_shared<const Entity>(Entity{"light", {}, {}});
		// else a folder
		return object;
	}

	Region Frustum(Random& random, const Vector3d& eye, const Vector3d& at, double wide)
	{
		const auto ahead = gmx::math::Normalized(at - eye);
		const auto side = gmx::math::Normalized(Cross(ahead, {0.1, 0.2, 1.0})) * wide, up = Cross(side, ahead) * random.Between(0.3, 1);
		return Region(std::array<Ray, 4>{Ray{eye, ahead - side - up}, {eye, ahead + side - up}, {eye, ahead + side + up}, {eye, ahead - side + up}});
	}

	// everything an index gives, against looking at all of a map
	void Compare(Random& random, const Table& objects, const SpatialIndex& index, const Vector3d& origin, double size)
	{
		std::map<Id, std::pair<ObjectPtr, Box>> all;
		objects.ForEach([&](const ObjectPtr& object) {
			const auto box = QuickBoundsOf(*object);
			ASSERT_EQ(index.BoundsOf(object->id), box);
			if (!box.Empty())
				all[object->id] = {object, box};
		});
		ASSERT_EQ(index.Size(), objects.Size());
		for (int i = 0; i < 20; ++i)
		{
			Ray ray{origin + random.In(size * 1.5), {}};
			ray.along = origin + random.In(size) - ray.from;
			if (i % 4 == 0)
				ray.along = {0, 0, -1};
			std::vector<std::pair<double, Id>> crossed;
			double enter, leave;
			for (const auto& [id, entry] : all)
			{
				if (Cross(entry.second, ray, enter, leave))
					crossed.emplace_back(enter, id);
			}
			std::ranges::sort(crossed);
			const auto along = index.Along(ray);
			ASSERT_EQ(along.size(), crossed.size());
			for (std::size_t k = 0; k < along.size(); ++k)
			{
				ASSERT_EQ(along[k].object, all[crossed[k].second].first);
				ASSERT_EQ(along[k].enter, crossed[k].first);
			}

			const auto at = origin + random.In(size), half = random.In(size * 0.3);
			const Vector3d wide{std::abs(half.x), std::abs(half.y), std::abs(half.z)};
			for (const auto& region : {Region(Box{at - wide, at + wide}), Frustum(random, ray.from, at, random.Between(0.01, 0.6))})
			{
				const auto found = index.In(region);
				std::size_t k = 0;
				for (const auto& [id, entry] : all)
				{
					const auto side = region.Roughly(entry.second);
					if (side == Side::Out)
						continue;
					ASSERT_LT(k, found.size());
					ASSERT_EQ(found[k].object, entry.first);
					ASSERT_EQ(found[k].inside, side == Side::In);
					++k;
				}
				ASSERT_EQ(k, found.size());

				std::vector<Id> each;
				index.Each(region, [&](const ObjectPtr& object, const Box& box) {
					EXPECT_EQ(box, all[object->id].second);
					each.push_back(object->id);
				});
				std::ranges::sort(each);
				ASSERT_TRUE(std::ranges::equal(each, found, {}, {}, [](const SpatialIndex::Found& one) { return one.object->id; }));

				// a third of them don't count
				const auto way = gmx::math::Normalized(ray.along);
				double low = Box::Infinity, high = -Box::Infinity;
				for (const auto& one : found)
				{
					if (one.object->id.value % 3 == 0)
						continue;
					const auto& box = all[one.object->id].second;
					for (int corner = 0; corner < 8; ++corner)
					{
						low = std::min(low, Dot(box.Corner(corner), way));
						high = std::max(high, Dot(box.Corner(corner), way));
					}
				}
				const auto span = index.SpanOf(region, way, [](const Object& object) { return object.id.value % 3 != 0; });
				ASSERT_EQ(span.has_value(), low <= high);
				if (span)
				{
					ASSERT_NEAR(span->low, low, 1e-6);
					ASSERT_NEAR(span->high, high, 1e-6);
				}
			}

			std::vector<std::pair<double, Id>> away;
			for (const auto& [id, entry] : all)
				away.emplace_back(entry.second.DistanceSqr(at), id);
			std::ranges::sort(away);
			const auto near = index.NearestTo(at, 10);
			ASSERT_EQ(near.size(), std::min<std::size_t>(10, away.size()));
			for (std::size_t k = 0; k < near.size(); ++k)
				ASSERT_EQ(near[k].object->id, away[k].second);
		}
	}
}

TEST(EditorBounds, PlacedAsTheGameDoes)
{
	Random random(1);
	for (int i = 0; i < 100; ++i)
	{
		Placement placement;
		placement.origin = random.In(1000);
		const gmx::math::Angle angles{float(random.Between(-360, 360)), float(random.Between(-360, 360)), float(random.Between(-360, 360))};
		placement.angles = {angles.pitch, angles.yaw, angles.roll};
		const auto matrix = MatrixOf(placement), expected = gmx::math::AngleMatrix(angles, placement.origin);
		for (int row = 0; row < 3; ++row)
		{
			for (int column = 0; column < 4; ++column)
				ASSERT_NEAR(matrix.m[row][column], expected.m[row][column], 1e-12);
		}
		placement.scale = {2.0, -3.0, 0.5};
		const auto point = random.In(100), there = VectorTransform(point, MatrixOf(placement));
		ASSERT_NEAR(Distance(VectorTransform(there, InverseOf(placement)), point), 0.0, 1e-9);
	}
}

TEST(EditorBounds, AroundEveryShape)
{
	Object object;
	EXPECT_TRUE(BoundsOf(object).Empty());
	object.shape = Block({10, 20, 30});
	object.placement = {{100, 0, 0}, {0, 90, 0}, {1, 1, 2}};
	const auto box = BoundsOf(object);
	EXPECT_NEAR(Distance(box.low, {80, -10, -60}), 0.0, 1e-9);
	EXPECT_NEAR(Distance(box.high, {120, 10, 60}), 0.0, 1e-9);

	// a light has the size it's given
	object = {};
	object.entity = std::make_shared<const Entity>(Entity{"light", {}, {}});
	EXPECT_EQ(BoundsOf(object), (Box{{-8, -8, -8}, {8, 8, 8}}));
	EXPECT_EQ(BoundsOf(object, [](const Object&) { return Box{{0, 0, 0}, {1, 2, 3}}; }), (Box{{0, 0, 0}, {1, 2, 3}}));

	// far out nothing is lost
	object.placement.origin = {4294967296.0, -4294967296.0, 4294967296.0};
	EXPECT_EQ(BoundsOf(object).Size(), (Vector3d{16, 16, 16}));

	Random random(2);
	object = Ground(random, 1000);
	const auto ground = BoundsOf(object);
	EXPECT_EQ(ground.low.x, -500.0);
	EXPECT_EQ(ground.high.y, 500.0);
	EXPECT_LT(ground.high.z, 50.01);
	EXPECT_GT(ground.high.z, 45.0);
	for (int i = 0; i < 200; ++i)
	{
		auto thing = Anything(random, {}, 1000);
		auto quick = QuickBoundsOf(thing);
		EXPECT_EQ(quick.Empty(), BoundsOf(thing).Empty());
		quick.low -= Vector3d{1e-9, 1e-9, 1e-9};
		quick.high += Vector3d{1e-9, 1e-9, 1e-9};
		EXPECT_TRUE(quick.Empty() || quick.Contains(BoundsOf(thing)));
	}
}

TEST(EditorRegion, BoxesAsTheirPlaces)
{
	Random random(3);
	int touching = 0, outside = 0, inside = 0;
	for (int i = 0; i < 3000; ++i)
	{
		const auto half = random.In(50);
		const Box box{{-std::abs(half.x), -std::abs(half.y), -std::abs(half.z)}, {std::abs(half.x), std::abs(half.y), std::abs(half.z)}};
		Placement placement;
		placement.origin = random.In(100);
		placement.angles = random.In(180);
		const auto matrix = MatrixOf(placement);
		const auto region = Frustum(random, random.In(200), random.In(60), random.Between(0.02, 0.5));
		const auto side = region.Against(box, matrix);
		bool any = false, all = true;
		for (int k = 0; k < 1000; ++k)
		{
			auto along = [&](int i, int at) { return box.low[i] + (box.high[i] - box.low[i]) * at / 9.0; };
			const bool in = region.Contains(VectorTransform({along(0, k % 10), along(1, k / 10 % 10), along(2, k / 100)}, matrix));
			any |= in;
			all &= in;
		}
		ASSERT_EQ(all, side == Side::In);
		ASSERT_TRUE(!any || side != Side::Out);
		Box around;
		for (int k = 0; k < 8; ++k)
			around.Add(VectorTransform(box.Corner(k), matrix));
		ASSERT_TRUE(side == Side::Out || region.Roughly(around) != Side::Out);
		touching += side == Side::Touches;
		outside += side == Side::Out;
		inside += side == Side::In;
	}
	EXPECT_GT(touching, 100);
	EXPECT_GT(outside, 100);
	EXPECT_GT(inside, 100);
	EXPECT_TRUE(Region(std::vector<Plane>{{{1, 0, 0}, 5}, {{-1, 0, 0}, -4}}).Bounds().Empty());
	EXPECT_TRUE(Region(std::vector<Plane>{{{0, 0, 1}, 5}}).Contains({1e9, -1e9, 6}));
}

TEST(EditorSpatialIndex, FollowsEdits)
{
	for (const Vector3d origin : {Vector3d{}, Vector3d{2147483648.0, -2147483648.0, 0.0}})
	{
		Random random(4);
		constexpr double Size = 20000.0;
		Document document;
		SpatialIndex index(document);
		Compare(random, document.Objects(), index, origin, Size);
		std::vector<Id> ids;
		for (int step = 0; step < 24; ++step)
		{
			const int count = std::array{1, 30, 700, 4000}[step % 4];
			document.Do("Change", [&](Document::Draft& draft) {
				if (step < 8 || step % 3 == 0)
				{
					for (int i = 0; i < count; ++i)
					{
						auto object = Anything(random, origin, Size);
						ids.push_back(object.id);
						draft.Put(std::move(object));
					}
					if (step == 1)
					{
						auto ground = Ground(random, 3 * Size);
						ground.id = random.Next();
						ground.placement.origin = origin;
						draft.Put(std::move(ground));
					}
				}
				const auto by = random.In(step % 5 ? 500 : Size);
				const std::size_t first = random.Below(static_cast<int>(ids.size()));
				for (std::size_t i = first; i < std::min(ids.size(), first + count); ++i)
				{
					const auto& object = draft.Find(ids[i]);
					if (!object)
						continue;
					auto moved = *object;
					if (step % 3 == 1)
						draft.Remove(ids[i]);
					else
					{
						moved.placement.origin += by;
						moved.hidden = random.Below(2);
						draft.Put(std::move(moved));
					}
				}
			});
			if (step % 5 == 4)
				document.Undo();
			if (step % 10 == 9)
				document.Redo();
			Compare(random, document.Objects(), index, origin, Size);
		}
		while (document.Undo())
			;
		EXPECT_EQ(index.Size(), 0u);
		EXPECT_TRUE(index.Bounds().Empty());
	}
}

TEST(EditorSpatialIndex, EditsAfterItsGone)
{
	Document document;
	{
		SpatialIndex index(document);
	}
	EXPECT_TRUE(document.Do("Add", [](auto& draft) { draft.Put({}); }));
}

TEST(EditorSpatialIndex, SizesCanChange)
{
	double size = 1.0;
	Document document;
	Object light;
	light.id = Id{5};
	light.entity = std::make_shared<const Entity>(Entity{"light", {}, {}});
	document.Do("Add", [&](auto& draft) { draft.Put(light); });
	SpatialIndex index(document, [&](const Object&) { return Box{{-size, -size, -size}, {size, size, size}}; });
	EXPECT_EQ(index.BoundsOf(light.id).high.x, 1.0);
	size = 4.0;
	index.Measure(std::vector{light.id, light.id, Id{6}});
	EXPECT_EQ(index.BoundsOf(light.id).high.x, 4.0);
	EXPECT_EQ(index.Along({{3, 3, 50}, {0, 0, -1}}).size(), 1u);
}

TEST(EditorPick, AsLookingAtAllObjects)
{
	for (const Vector3d origin : {Vector3d{}, Vector3d{-2147483648.0, 2147483648.0, 0.0}})
	{
		Random random(5);
		Document document;
		document.Do("Add", [&](auto& draft) {
			for (int i = 0; i < 1500; ++i)
			{
				auto object = Anything(random, origin, 3000);
				object.hidden = random.Below(5) == 0;
				object.locked = random.Below(5) == 0;
				draft.Put(std::move(object));
			}
			auto ground = Ground(random, 8000);
			ground.id = random.Next();
			ground.placement.origin = origin - Vector3d{0, 0, 500};
			draft.Put(std::move(ground));
		});
		SpatialIndex index(document, [](const Object&) { return Box{{-100, -60, -80}, {100, 60, 80}}; });
		PickChoice choice;
		int hits = 0;
		std::map<std::size_t, int> kinds;
		for (int i = 0; i < 400; ++i)
		{
			Ray ray{origin + random.In(5000), {}};
			ray.along = gmx::math::Normalized(origin + random.In(2500) - ray.from) * random.Between(0.1, 10);
			choice.hidden = i % 7 == 0;
			choice.backs = i % 5 != 0;
			const auto all = PickAll(document, index, ray, choice);
			std::map<Id, double> expected;
			document.Objects().ForEach([&](const ObjectPtr& object) {
				if (object->locked || (object->hidden && !choice.hidden))
					return;
				if (auto hit = PickOn(object, ray, choice, index.Sizes()))
					expected[object->id] = hit->along;
			});
			ASSERT_EQ(all.size(), expected.size()) << i;
			for (const auto& hit : all)
			{
				ASSERT_EQ(expected.at(hit.object->id), hit.along);
				++kinds[hit.object->shape.index()];
				auto box = BoundsOf(*hit.object, index.Sizes());
				box.low -= Vector3d{1e-3, 1e-3, 1e-3};
				box.high += Vector3d{1e-3, 1e-3, 1e-3};
				ASSERT_TRUE(box.Contains(hit.point));
				ASSERT_NEAR(Length(hit.normal), 1.0, 1e-6);
			}
			const auto first = Pick(document, index, ray, choice);
			ASSERT_EQ(first.object, all.empty() ? nullptr : all[0].object);
			hits += !all.empty();

			const auto region = Frustum(random, ray.from, origin + random.In(2500), random.Between(0.01, 0.4));
			if (i % 10)
				continue;
			for (const bool whole : {false, true})
			{
				const auto in = PickIn(document, index, region, whole, choice);
				std::vector<ObjectPtr> looked;
				document.Objects().ForEach([&](const ObjectPtr& object) {
					const auto side = Against(*object, region, index.Sizes());
					if (!object->locked && (choice.hidden || !object->hidden) && (whole ? side == Side::In : side != Side::Out))
						looked.push_back(object);
				});
				ASSERT_EQ(in, looked) << i << whole;
			}
		}
		EXPECT_GT(hits, 200);
		// an entity, and each kind of shape
		EXPECT_EQ(kinds.size(), 7u);
	}
}

TEST(EditorPick, ExactPlaces)
{
	Document document;
	Object block;
	block.id = Id{1};
	block.shape = Block({10, 10, 10});
	// turned, stretched and mirrored, far from the middle of the map
	const Vector3d far{2147483648.0, -2147483648.0, 4096.0};
	block.placement = {far, {0, 90, 0}, {2, -1, 1}};
	document.Do("Add", [&](auto& draft) { draft.Put(block); });
	SpatialIndex index(document);
	const auto hit = Pick(document, index, {far + Vector3d{3, 200, 4}, {0, -2, 0}});
	ASSERT_TRUE(hit.object);
	EXPECT_NEAR(hit.along, 90.0, 1e-6);
	EXPECT_NEAR(Distance(hit.point, far + Vector3d{3, 20, 4}), 0.0, 1e-6);
	EXPECT_NEAR(hit.normal.y, 1.0, 1e-9);
	ASSERT_TRUE(hit.mesh);
	EXPECT_FALSE(hit.mesh->back);
	EXPECT_NEAR(hit.mesh->point.x, 10.0, 1e-6);
	EXPECT_FALSE(Pick(document, index, {far + Vector3d{11, 200, 4}, {0, -2, 0}}).object);
	EXPECT_FALSE(Pick(document, index, {far, {0, 0, 0}}).object);

	// flattened to nothing
	block.placement = {{}, {0, 0, 30}, {1, 1, 0}};
	document.Do("Flatten", [&](auto& draft) { draft.Put(block); });
	const auto flat = Pick(document, index, {{3, 4, 100}, {0, 0, -1}});
	ASSERT_TRUE(flat.object);
	EXPECT_NEAR(flat.point.z, 4.0 * std::tan(gmx::math::DegToRad(30)), 1e-3);
	EXPECT_EQ(PickIn(document, index, Region(Box{{-20, -20, -20}, {20, 20, 20}}), true).size(), 1u);
	EXPECT_EQ(PickIn(document, index, Region(Box{{0, 0, 6}, {20, 20, 20}})).size(), 0u);
	EXPECT_EQ(PickIn(document, index, Region(Box{{0, 0, 2}, {20, 20, 20}})).size(), 1u);
}

TEST(EditorPick, GroundInRegions)
{
	Random random(7);
	auto ground = Ground(random, 1000);
	ground.id = Id{1};
	for (int i = 0; i < 500; ++i)
	{
		const Vector3d at{random.Between(-600, 600), random.Between(-600, 600), random.Between(-60, 60)};
		const double size = random.Between(1, 30);
		const Region region(Box{at - Vector3d{size, size, size}, at + Vector3d{size, size, size}});
		// places all over it
		bool any = false;
		for (int k = 0; k < 100; ++k)
		{
			const Ray down{{at.x + size * (k % 10 / 4.5 - 1), at.y + size * (k / 10 / 4.5 - 1), at.z + size}, {0, 0, -1}, 2 * size};
			any |= PickOn(std::make_shared<const Object>(ground), down).has_value();
		}
		const auto side = Against(ground, region);
		ASSERT_NE(side, Side::In);
		ASSERT_TRUE(!any || side == Side::Touches) << i;
		if (at.z - size > 50 || at.z + size < -50)
		{
			ASSERT_EQ(side, Side::Out);
		}
	}
	EXPECT_EQ(Against(ground, Region(Box{{-501, -501, -51}, {501, 501, 51}})), Side::In);
	EXPECT_EQ(Against(ground, Region(Box{{-501, -501, -51}, {480, 501, 51}})), Side::Touches);
}

TEST(EditorPick, HiddenAndLockedFolders)
{
	Document document;
	Object top, inner, block;
	top.id = Id{1};
	inner.id = Id{2};
	inner.folder = top.id;
	block.id = Id{3};
	block.folder = inner.id;
	block.shape = Block({10, 10, 10});
	auto put = [&](const Object& object) { document.Do("Put", [&](auto& draft) { draft.Put(object); }); };
	put(top);
	put(inner);
	put(block);
	SpatialIndex index(document);
	const Ray ray{{0, 0, 100}, {0, 0, -1}};
	const Region around(Box{{-20, -20, -20}, {20, 20, 20}});
	PickChoice choice;
	EXPECT_TRUE(Pick(document, index, ray).object);
	EXPECT_EQ(PickIn(document, index, around, true).size(), 1u);
	top.locked = true;
	put(top);
	EXPECT_FALSE(Pick(document, index, ray).object);
	EXPECT_TRUE(PickIn(document, index, around).empty());
	choice.locked = true;
	EXPECT_TRUE(Pick(document, index, ray, choice).object);
	top.hidden = true;
	put(top);
	EXPECT_FALSE(Pick(document, index, ray, choice).object);
	choice.hidden = true;
	EXPECT_TRUE(Pick(document, index, ray, choice).object);
	choice.skip = [](const Object& object) { return object.id == Id{3}; };
	EXPECT_FALSE(Pick(document, index, ray, choice).object);
	// a folder in itself
	top.hidden = top.locked = false;
	top.folder = inner.id;
	put(top);
	EXPECT_TRUE(Pick(document, index, ray).object);
}

TEST(EditorPick, Buildings)
{
	// both ways around, the ground runs under them
	for (const bool turned : {false, true})
	{
		Buildings buildings;
		buildings.outlines.faceFirst.push_back(0);
		buildings.outlines.faceSize.push_back(4);
		std::vector<Vector3d> outline{{0, 0, 0}, {0, 100, 0}, {100, 100, 0}, {100, 0, 0}};
		if (turned)
			std::ranges::reverse(outline);
		for (const auto& point : outline)
		{
			buildings.outlines.cornerVerts.push_back(buildings.outlines.VertexCount());
			buildings.outlines.positions.push_back({point.x, point.y, point.z});
		}
		buildings.values.faces.push_back({200.0f, 0, 0, 0, 0});
		Object object;
		object.id = Id{1};
		object.placement.origin = {1000, 0, 0};
		object.shape = std::make_shared<const Buildings>(std::move(buildings));
		const auto shared = std::make_shared<const Object>(std::move(object));
		// at each wall from outside, and down on the roof
		for (const auto& [from, along, at] : {std::tuple(Vector3d{500, 50, 100}, Vector3d{1, 0, 0}, 500.0), {Vector3d{1500, 50, 100}, Vector3d{-1, 0, 0}, 400.0},
				 {Vector3d{1050, -500, 100}, Vector3d{0, 1, 0}, 500.0}, {Vector3d{1050, 500, 100}, Vector3d{0, -1, 0}, 400.0}, {Vector3d{1050, 50, 900}, Vector3d{0, 0, -1}, 700.0}})
		{
			const auto hit = PickOn(shared, Ray{from, along});
			ASSERT_TRUE(hit) << turned;
			EXPECT_NEAR(hit->along, at, 1e-9) << turned;
			EXPECT_NEAR(Dot(hit->normal, along), -1.0, 1e-9) << turned;
		}
	}
}

TEST(EditorPick, CurvesAndGround)
{
	Random random(6);
	Document document;
	auto ground = Ground(random, 1000);
	ground.id = Id{1};
	hammermesh::CurveData line;
	line.points.resize(2);
	line.points[0].position[0] = -100;
	line.points[1].position[0] = 100;
	line.splines.push_back({0, 2, hammermesh::PolySpline, 0, 0, 1});
	Object curve;
	curve.id = Id{2};
	curve.placement.origin = {300, 0, 60};
	curve.shape = std::make_shared<const Curve>(line);
	document.Do("Add", [&](auto& draft) {
		draft.Put(ground);
		draft.Put(curve);
	});
	SpatialIndex index(document);
	// 4 units wide a thousand away
	const auto on = Pick(document, index, {{350, 3.5, 1060}, {0, 0, -1}});
	EXPECT_EQ(on.object->id, curve.id);
	EXPECT_NEAR(Distance(on.point, {350, 0, 60}), 0.0, 1e-9);
	const auto beside = Pick(document, index, {{350, 4.5, 1060}, {0, 0, -1}});
	EXPECT_EQ(beside.object->id, ground.id);
	EXPECT_LE(std::abs(beside.point.z), 50.0);
	// every way across the ground ends in it, its holes aside
	for (int i = 0; i < 2000; ++i)
	{
		const Vector3d to{random.Between(-490, 490), random.Between(-490, 490), 0};
		const double step = 1000.0 / 99.0, x = (to.x + 500) / step, y = (to.y + 500) / step;
		const bool hole = x > 30 && x < 65 && y > 30 && y < 65;
		const auto hit = Pick(document, index, {{to.x, to.y, 1000}, {0, 0, -1}});
		if (!hole)
		{
			ASSERT_TRUE(hit.object);
		}
		if (x > 33 && x < 62 && y > 33 && y < 62)
		{
			ASSERT_FALSE(hit.object);
		}
	}
}
