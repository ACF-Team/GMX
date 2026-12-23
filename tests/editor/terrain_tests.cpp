#include "editor/terrain.h"
#include "editor/terrain_brush.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <memory>

namespace gmx::editor
{
	namespace
	{
		using hammermesh::ChannelHeight;
		using hammermesh::ChannelHoles;
		using hammermesh::ChannelMaterial;

		const std::vector<std::string> Six{"a", "b", "c", "d", "e", "f"};

		const Heightmap& Of(const Object& object) { return *std::get<HeightmapPtr>(object.shape); }
		GroundSize SizeOfGround(const Object& object) { return GroundSizeOf(object, Of(object).grid); }

		Object Changed(const Object& object, const std::function<void(Heightmap&)>& fn)
		{
			auto changed = object;
			auto heightmap = Of(object);
			fn(heightmap);
			changed.shape = std::make_shared<const Heightmap>(std::move(heightmap));
			PutTogether(changed);
			return changed;
		}

		/// Hills under a paint layer, rock where it's steep
		Object Hills(double size = 16384.0, double spacing = 32.0)
		{
			return Changed(MakeGround(size, size, spacing, Six), [](Heightmap& heightmap) {
				auto rock = LayerSettings(LayerKind::Noise, 3);
				SetSetting(rock, "affects", "2");
				SetSetting(rock, "slope", "20 90");
				SetSetting(rock, "material", "3");
				heightmap.layers.insert(heightmap.layers.begin(), {LayerSettings(LayerKind::Noise, 2), {}});
				heightmap.layers.push_back({rock, {}});
			});
		}

		/// By channel and place
		std::map<std::pair<int, std::uint32_t>, HeightTilePtr> Tiles(const Heightmap& heightmap)
		{
			std::map<std::pair<int, std::uint32_t>, HeightTilePtr> tiles;
			for (const auto& tile : heightmap.result)
				EXPECT_TRUE(tiles.emplace(std::pair(tile->channel, tile->y * hammermesh::TilesAcross(heightmap.grid.pointsX, heightmap.grid.tilePoints) + tile->x), tile).second);
			return tiles;
		}

		void ExpectSame(const Heightmap& a, const Heightmap& b)
		{
			const auto left = Tiles(a), right = Tiles(b);
			ASSERT_EQ(left.size(), right.size());
			for (const auto& [place, tile] : left)
			{
				ASSERT_TRUE(right.contains(place)) << place.first << " " << place.second;
				const auto& other = *right.at(place);
				EXPECT_TRUE(*tile == other) << place.first << " " << place.second << " base " << tile->base << " " << other.base << " step " << tile->step << " " << other.step;
			}
		}

		/// All of it put together again from its layers
		Heightmap Whole(const Object& object, HeightmapPtr heightmap)
		{
			auto whole = *heightmap;
			whole.result.clear();
			PutTogether(whole, SizeOfGround(object), static_cast<int>(GroundMaterials(object).size()));
			return whole;
		}

		std::unique_ptr<GroundStroke> StrokeOn(const Object& object, const GroundBrush& brush, std::size_t layer = 0)
		{
			return std::make_unique<GroundStroke>(std::get<HeightmapPtr>(object.shape), SizeOfGround(object), static_cast<int>(GroundMaterials(object).size()), layer, brush);
		}

		float ValueAt(const Heightmap& heightmap, std::uint16_t channel, int x, int y)
		{
			std::vector<float> values;
			TileIndex(heightmap.grid, heightmap.result).Read(channel, {x, y, x + 1, y + 1}, values);
			return values.front();
		}

		bool Shares(const Heightmap& a, const Heightmap& b, std::uint32_t x, std::uint32_t y)
		{
			auto find = [&](const Heightmap& in) { return *std::ranges::find_if(in.result, [&](const HeightTilePtr& tile) { return tile->x == x && tile->y == y && tile->channel == ChannelHeight; }); };
			return find(a) == find(b);
		}
	}

	TEST(EditorTerrain, MakesOne)
	{
		const auto ground = MakeGround(1000.0, 520.0, 32.0, std::vector<std::string>{"nature/grass", "nature/rock"});
		EXPECT_EQ(Of(ground).grid.pointsX, 32u);
		EXPECT_EQ(Of(ground).grid.pointsY, 17u);
		EXPECT_EQ(SizeOfGround(ground).stepX, 32.0);
		EXPECT_EQ(GroundMaterials(ground), (std::vector<std::string>{"nature/grass", "nature/rock"}));
		EXPECT_TRUE(Of(ground).result.empty());
		auto object = ground;
		auto settings = *ground.settings;
		SetGroundMaterials(settings, std::vector<std::string>{"nature/sand"});
		object.settings = std::make_shared<const Settings>(settings);
		EXPECT_EQ(GroundMaterials(object), (std::vector<std::string>{"nature/sand"}));
	}

	TEST(EditorTerrain, PartsAreAsTheWhole)
	{
		const auto ground = Hills();
		auto heightmap = Of(ground);
		// a rectangle over four tiles, a point at a time and all at once
		const GroundStack stack(heightmap, SizeOfGround(ground), 6);
		const auto all = stack.Patch(PointsOf(heightmap.grid));
		const auto part = stack.Patch({250, 251, 262, 263});
		for (int y = 251; y < 263; ++y)
		{
			for (int x = 250; x < 262; ++x)
			{
				ASSERT_EQ(part.heights[part.rect.At(x, y)], all.heights[all.rect.At(x, y)]);
				ASSERT_EQ(part.amounts[3][part.rect.At(x, y)], all.amounts[3][all.rect.At(x, y)]);
			}
		}
		// and some tiles after the others
		heightmap.result.clear();
		const std::vector<std::uint32_t> some{1, 3}, others{0, 2, 4, 5, 6, 7, 8};
		PutTogether(heightmap, SizeOfGround(ground), 6, some);
		PutTogether(heightmap, SizeOfGround(ground), 6, others);
		ExpectSame(heightmap, Of(ground));
	}

	TEST(EditorTerrain, StrokesAreAsTheWhole)
	{
		const auto ground = Hills(24576.0);
		for (const auto tool : {GroundTool::Raise, GroundTool::Smooth, GroundTool::Flatten, GroundTool::Erode, GroundTool::Paint, GroundTool::Holes})
		{
			for (const bool turned : {false, true})
			{
				SCOPED_TRACE(static_cast<int>(tool) * 10 + turned);
				GroundBrush brush{.tool = tool, .radius = 700.0, .turned = turned, .slot = 2};
				const auto stroke = StrokeOn(ground, brush, 1);
				stroke->To(-900.0, -300.0);
				stroke->Now();
				stroke->To(600.0, 200.0);
				const auto shown = stroke->Now();
				stroke->To(8300.0, 200.0);
				const auto done = stroke->Done();
				ExpectSame(*done, Whole(ground, done));
				EXPECT_NE(shown, done);
				// far from it all is still shared
				EXPECT_TRUE(Shares(*done, Of(ground), 0, 0));
				EXPECT_EQ(done->layers[0].tiles.size(), 0u);
				EXPECT_EQ(done->layers[2].tiles.size(), 0u);
			}
		}
	}

	TEST(EditorTerrain, RaisesAndLowers)
	{
		const auto ground = MakeGround(8192.0, 8192.0, 32.0, Six);
		for (const bool turned : {false, true})
		{
			const auto stroke = StrokeOn(ground, {.radius = 512.0, .turned = turned});
			stroke->To(0.0, 0.0);
			const auto done = stroke->Done();
			const float middle = ValueAt(*done, ChannelHeight, 128, 128);
			EXPECT_GT(turned ? -middle : middle, 1.0f);
			EXPECT_EQ(ValueAt(*done, ChannelHeight, 128 + 17, 128), 0.0f);
			// the same on every side
			EXPECT_EQ(ValueAt(*done, ChannelHeight, 128 + 8, 128), ValueAt(*done, ChannelHeight, 128 - 8, 128));
			EXPECT_EQ(ValueAt(*done, ChannelHeight, 128 + 8, 128), ValueAt(*done, ChannelHeight, 128, 128 - 8));
		}
	}

	TEST(EditorTerrain, StrokesDontDependOnHowTheMouseWent)
	{
		const auto ground = Hills(8192.0);
		const auto one = StrokeOn(ground, {.radius = 400.0}, 1), other = StrokeOn(ground, {.radius = 400.0}, 1);
		one->To(-1000.0, 0.0);
		one->To(1000.0, 0.0);
		other->To(-1000.0, 0.0);
		for (int i = 1; i <= 100; ++i)
		{
			other->To(-1000.0 + i * 20.0, 0.0);
			if (i % 7 == 0)
				other->Now();
		}
		std::vector<float> a, b;
		const auto left = one->Done(), right = other->Done();
		TileIndex(left->grid, left->result).Read(ChannelHeight, PointsOf(left->grid), a);
		TileIndex(right->grid, right->result).Read(ChannelHeight, PointsOf(right->grid), b);
		for (std::size_t i = 0; i < a.size(); ++i)
			ASSERT_NEAR(a[i], b[i], 0.25f);
	}

	TEST(EditorTerrain, RampsFromOneHeightToAnother)
	{
		const auto ground = Hills(8192.0);
		const auto stroke = StrokeOn(ground, {.tool = GroundTool::Ramp, .radius = 300.0, .strength = 1.0}, 1);
		stroke->Ramp({-1000.0, 0.0, 100.0}, {1000.0, 0.0, 500.0});
		const auto done = stroke->Done();
		EXPECT_NEAR(ValueAt(*done, ChannelHeight, 128, 128), 300.0f, 0.1f);
		EXPECT_NEAR(ValueAt(*done, ChannelHeight, 128 + 25, 128), 300.0f + 400.0f * 25.0f * 32.0f / 2000.0f, 0.1f);
		ExpectSame(*done, Whole(ground, done));
	}

	TEST(EditorTerrain, CutsHolesAndFillsThem)
	{
		const auto ground = MakeGround(8192.0, 8192.0, 32.0, Six);
		const auto cut = StrokeOn(ground, {.tool = GroundTool::Holes, .radius = 200.0});
		cut->To(0.0, 0.0);
		auto holed = ground;
		holed.shape = cut->Done();
		const Heights heights(Of(holed), 8192.0, 8192.0);
		EXPECT_TRUE(heights.Hole(128, 128));
		EXPECT_FALSE(heights.Hole(140, 128));
		// in a layer under it too
		auto below = Of(holed);
		below.layers.push_back({LayerSettings(LayerKind::Paint, 2), {}});
		holed.shape = std::make_shared<const Heightmap>(below);
		for (const std::size_t layer : {0, 1})
		{
			const auto fill = StrokeOn(holed, {.tool = GroundTool::Holes, .radius = 300.0, .turned = true}, layer);
			fill->To(0.0, 0.0);
			fill->Now();
			fill->To(50.0, 0.0);
			const auto done = fill->Done();
			EXPECT_FALSE(Heights(*done, 8192.0, 8192.0).Hole(128, 128));
			ExpectSame(*done, Whole(holed, done));
		}
	}

	TEST(EditorTerrain, PaintsAndErasesMaterials)
	{
		auto ground = MakeGround(8192.0, 8192.0, 32.0, Six);
		auto paint = [&](int slot, bool turned) {
			const auto stroke = StrokeOn(ground, {.tool = GroundTool::Paint, .radius = 512.0, .strength = 1.0, .turned = turned, .slot = slot});
			stroke->To(0.0, 0.0);
			ground.shape = stroke->Done();
		};
		paint(2, false);
		EXPECT_EQ(ValueAt(Of(ground), ChannelMaterial + 2, 128, 128), 1.0f);
		EXPECT_EQ(ValueAt(Of(ground), ChannelMaterial + 2, 128 + 17, 128), 0.0f);
		paint(1, false);
		EXPECT_EQ(ValueAt(Of(ground), ChannelMaterial + 1, 128, 128), 1.0f);
		EXPECT_EQ(ValueAt(Of(ground), ChannelMaterial + 2, 128, 128), 0.0f);
		// the first one has no channel of its own in the result
		paint(0, false);
		EXPECT_EQ(ValueAt(Of(ground), ChannelMaterial + 1, 128, 128), 0.0f);
		paint(3, false);
		paint(3, true);
		EXPECT_EQ(ValueAt(Of(ground), ChannelMaterial + 3, 128, 128), 0.0f);
	}

	TEST(EditorTerrain, FourMaterialsAChunkAtMost)
	{
		auto ground = MakeGround(8192.0, 8192.0, 32.0, Six);
		const double places[][2] = {{-2000, -2000}, {-1000, -2000}, {-2000, -1000}, {-1000, -1000}, {-1500, -3000}};
		for (int slot = 1; slot < 6; ++slot)
		{
			const auto stroke = StrokeOn(ground, {.tool = GroundTool::Paint, .radius = slot == 2 ? 200.0 : 400.0, .strength = 1.0, .slot = slot});
			stroke->To(places[slot - 1][0], places[slot - 1][1]);
			ground.shape = stroke->Done();
		}
		const auto& heightmap = Of(ground);
		std::vector<int> used;
		std::vector<float> values;
		for (int slot = 1; slot < 6; ++slot)
		{
			TileIndex(heightmap.grid, heightmap.result).Read(static_cast<std::uint16_t>(ChannelMaterial + slot), {0, 0, 129, 129}, values);
			if (std::ranges::any_of(values, [](float value) { return value > 0.0f; }))
				used.push_back(slot);
		}
		// with the first
		EXPECT_EQ(used, (std::vector<int>{3, 4, 5}));
		ExpectSame(heightmap, Whole(ground, std::get<HeightmapPtr>(ground.shape)));
	}

	TEST(EditorTerrain, KeepsWhatItsLayersDontGive)
	{
		// as from a program with other noise
		auto ground = Hills(16384.0);
		auto other = Of(ground);
		for (auto& tile : other.result)
		{
			if (tile->channel != ChannelHeight)
				continue;
			auto moved = *tile;
			moved.base += 100.0f;
			tile = std::make_shared<const HeightTile>(std::move(moved));
		}
		ground.shape = std::make_shared<const Heightmap>(std::move(other));
		const auto stroke = StrokeOn(ground, {.radius = 500.0}, 1);
		stroke->To(0.0, 0.0);
		const auto done = stroke->Done();
		EXPECT_NEAR(ValueAt(*done, ChannelHeight, 300, 300), ValueAt(Of(ground), ChannelHeight, 300, 300), 0.02f);
		EXPECT_GT(ValueAt(*done, ChannelHeight, 256, 256), ValueAt(Of(ground), ChannelHeight, 256, 256) + 10.0f);
	}

	TEST(EditorTerrain, ResizesAroundWhatsThere)
	{
		auto ground = MakeGround(8192.0, 8192.0, 32.0, Six);
		const auto stroke = StrokeOn(ground, {.radius = 900.0});
		stroke->To(1000.0, 500.0);
		ground.shape = stroke->Done();
		const auto before = HeightsOf(ground, std::get<HeightmapPtr>(ground.shape));
		for (const auto& [x, y, spacing] : {std::array{12000.0, 9000.0, 32.0}, std::array{8192.0, 8192.0, 16.0}, std::array{5000.0, 6000.0, 32.0}})
		{
			auto resized = ground;
			ResizeGround(resized, x, y, spacing);
			const auto after = HeightsOf(resized, std::get<HeightmapPtr>(resized.shape));
			EXPECT_NEAR(SizeOfGround(resized).sizeX, x, 33.0);
			for (double at = 200.0; at < 1800.0; at += 32.0)
				ASSERT_NEAR(after->Over(at, 512.0), before->Over(at, 512.0), spacing == 32.0 ? 0.02 : 0.5);
			ExpectSame(Of(resized), Whole(resized, std::get<HeightmapPtr>(resized.shape)));
		}
	}

	TEST(EditorTerrain, HeightsOverAnyPlace)
	{
		const auto ground = Hills(8192.0);
		const auto heights = HeightsOf(ground, std::get<HeightmapPtr>(ground.shape));
		for (int i = 0; i < 50; ++i)
		{
			const double x = -4000.0 + i * 161.3, y = 3900.0 - i * 157.7;
			const auto hit = heights->Cast({{x, y, 5000.0}, {0.0, 0.0, -1.0}});
			ASSERT_TRUE(hit);
			EXPECT_NEAR(heights->Over(x, y), 5000.0 - hit->along, 1.0e-6);
		}
		EXPECT_EQ(heights->Over(1.0e6, 0.0), heights->Over(4096.0, 0.0));
	}

	TEST(EditorTerrain, TakesPictures)
	{
		HeightPicture picture{5, 5, std::vector<std::uint16_t>(25)};
		picture.values[2] = 65535;
		auto ground = MakeGround(4096.0, 4096.0, 32.0, Six);
		ground = Changed(ground, [&](Heightmap& heightmap) {
			auto settings = LayerSettings(LayerKind::Elevation, 2);
			SetSetting(settings, "low", "-100");
			SetSetting(settings, "high", "900");
			heightmap.layers.insert(heightmap.layers.begin(), {settings, TilesOfPicture(heightmap.grid, picture)});
		});
		// the top row is north
		EXPECT_NEAR(ValueAt(Of(ground), ChannelHeight, 64, 128), 900.0f, 0.1f);
		EXPECT_NEAR(ValueAt(Of(ground), ChannelHeight, 64, 0), -100.0f, 0.1f);
	}
}
