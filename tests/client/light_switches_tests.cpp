#include "gmx/client/lamps.h"
#include "gmx/client/light_switches.h"

#include "level/test_level.h"

#include <gtest/gtest.h>

#include <cmath>
#include <map>
#include <string>
#include <vector>

using namespace gmx;
using namespace gmx::client;

TEST(LightSwitches, ALetterIsHowBright)
{
	LightSwitch light;
	EXPECT_EQ(light.At("m", 0.0f, 0.0).bright, 1.0f);
	EXPECT_EQ(light.At("a", 0.0f, 1.0).lit, 0.0f);
	EXPECT_EQ(light.At("m", 0.0f, 2.0).lit, 1.0f);
	EXPECT_NEAR(light.At("z", 0.0f, 3.0).bright, 25.0f / 12.0f, 1e-6f);
	EXPECT_EQ(light.At("", 0.0f, 4.0).bright, 1.0f);
	// ten letters a second, over and over
	EXPECT_EQ(light.At("amg", 0.0f, 6.05).bright, 0.0f);
	EXPECT_EQ(light.At("amg", 0.0f, 6.05).lit, 1.0f);
	EXPECT_EQ(light.At("amg", 0.0f, 6.15).bright, 1.0f);
	EXPECT_EQ(light.At("amg", 0.0f, 6.25).bright, 0.5f);
	EXPECT_EQ(light.At("amg", 0.0f, 6.35).bright, 0.0f);
	EXPECT_TRUE(std::isfinite(light.At("AM\x01~", 0.0f, -5.0).bright));
}

TEST(LightSwitches, SomeTakeTheirTime)
{
	LightSwitch light;
	// how they are when one joins
	EXPECT_EQ(light.At("a", 10.0f, 100.0).lit, 0.0f);
	EXPECT_EQ(light.At("m", 10.0f, 100.0).lit, 0.0f);
	EXPECT_NEAR(light.At("m", 10.0f, 104.0).lit, 0.4f, 1e-6f);
	// back from where they are, as bright as they were
	EXPECT_NEAR(light.At("a", 10.0f, 106.0).lit, 0.2f, 1e-6f);
	EXPECT_EQ(light.At("a", 10.0f, 106.0).bright, 1.0f);
	EXPECT_EQ(light.At("a", 10.0f, 120.0).lit, 0.0f);
	EXPECT_EQ(light.At("m", 10.0f, 200.0).lit, 1.0f);
	// the time a new map starts with
	EXPECT_EQ(light.At("m", 10.0f, 1.0).lit, 1.0f);
}

namespace
{
	/// A lamp model with a light on an arm and a spot, two of its plants, and lights in the world
	std::shared_ptr<const level::Level> Lit()
	{
		auto map = level::test::MakeMap();
		gmxmap::StringTable strings;
		strings.Add("concrete/concretefloor001a");
		strings.Add("concrete");
		const auto city = strings.Add("city"), hall = strings.Add("hall");
		map.lumps[gmxmap::StringsLump].data = strings.Write();
		map.lumps[gmxmap::ModelsLump].data = gmxmap::BytesOf(std::vector<gmxmap::Model>{{}});
		map.lumps[gmxmap::FoliageModelsLump].data = gmxmap::BytesOf(std::vector<gmxmap::FoliageModel>{{0, 0}, {0, 0}});
		map.lumps[gmxmap::FoliageCellsLump].data = gmxmap::BytesOf(std::vector<gmxmap::FoliageCell>{{{0, 0}, 0, 3, -100.0f, 1.0f}});
		std::vector<gmxmap::Foliage> plants(3);
		for (auto& plant : plants)
			plant.x = 8000, plant.y = 4000, plant.size = 48;
		plants[1].turn = 32;
		plants[1].size = 112;
		plants[2].model = 1;
		map.lumps[gmxmap::FoliageLump].data = gmxmap::BytesOf(plants);
		gmxmap::Light light{};
		light.color[0] = 4.0f, light.color[1] = 2.0f;
		light.linear = 0.01f;
		light.distance = 1500.0f;
		light.normal[0] = 1.0f;
		light.behind = 0.5f;
		light.size = 20.0f;
		light.seconds = 5.0f;
		light.style = 32;
		light.name = city;
		auto spot = light, dark = light;
		spot.flags = gmxmap::LightIsSpot;
		spot.normal[0] = 0.0f, spot.normal[2] = -1.0f;
		spot.inner = 0.9f, spot.outer = 0.5f;
		spot.style = 0, spot.name = gmxmap::NoIndex, spot.seconds = 0.0f, spot.size = 0.0f;
		dark.color[0] = dark.color[1] = 0.0f;
		dark.style = 33, dark.name = hall;
		map.lumps[gmxmap::LightsLump].data = gmxmap::BytesOf(std::vector<gmxmap::Light>{light, spot, dark});
		map.lumps[gmxmap::LightPlacesLump].data = gmxmap::BytesOf(std::vector<gmxmap::LightPlace>{
			{{100.0, 0.0, 480.0}, 0, gmxmap::LightOnFoliage, 0, 0},
			{{-3000.0, -3000.0, 200.0}, 1, gmxmap::LightInWorld, 0, 0},
			{{32.0, 32.0, 200.0}, 1, gmxmap::LightInWorld, 0, 0},
			{{90000.0, 0.0, 200.0}, 1, gmxmap::LightInWorld, 0, 0},
			{{-3000.0, -3000.0, 200.0}, 2, gmxmap::LightInWorld, 0, 0},
			{{0.0, 0.0, 0.0}, 1, 9, 77, 0},
		});
		auto loaded = level::Level::Load("test", std::move(map));
		EXPECT_TRUE(loaded) << loaded.error();
		return loaded ? *loaded : nullptr;
	}

	float High(const GmxLamp& lamp) { return static_cast<float>(lamp.more & 0xFFFFu) * 0.25f; }
}

TEST(LightSwitches, ByNameAndStyle)
{
	const auto level = Lit();
	ASSERT_TRUE(level);
	LightSwitches switches(*level);
	std::map<unsigned, std::string> styles{{0, "m"}, {32, "a"}, {33, "z"}};
	auto styleOf = [&](unsigned style) { return styles.at(style); };
	switches.Update(0.0, styleOf);
	EXPECT_EQ(switches.Named("city"), 0.0);
	EXPECT_NEAR(switches.Named("hall").value_or(0.0), 25.0 / 12.0, 1e-6);
	EXPECT_FALSE(switches.Named("nobody"));
	EXPECT_EQ(switches.Amounts()[switches.Of(1)].lit, 1.0f);
	styles[32] = "m";
	switches.Update(1.0, styleOf);
	EXPECT_NEAR(switches.Named("city").value_or(0.0), 0.2, 1e-6);
}

TEST(Lamps, StandWhereTheirPlantsAndPlacesSay)
{
	const auto level = Lit();
	ASSERT_TRUE(level);
	const auto lamps = LampsOf(*level, LightSwitches(*level));
	// two on plants and three in the world. The dark one, the other model's plant and what stands on nothing there is have none
	ASSERT_EQ(lamps.lamps.size(), 5u);
	std::size_t onPlants = 0, overGround = 0;
	for (const auto& cell : lamps.cells)
	{
		for (unsigned i = cell.first; i < cell.first + cell.count; ++i)
		{
			const auto& lamp = lamps.lamps[i];
			EXPECT_TRUE(lamp.x >= cell.low[0] && lamp.x < cell.high[0] && lamp.y >= cell.low[1] && lamp.y < cell.high[1]);
			const auto& kind = lamps.kinds[lamp.what & 0xFFFFu];
			EXPECT_GE(cell.reach + 0.1f, std::sqrt(kind.fadeTo * kind.fadeTo - High(lamp) * High(lamp)));
			if (kind.outer < -1.0f)
			{
				++onPlants;
				EXPECT_EQ(lamp.foot, -100.0f);
				const bool turned = lamp.more >> 16 != 0;
				// the second one is twice as big and faces y
				EXPECT_NEAR(High(lamp), turned ? 960.0f : 480.0f, 0.2f);
				EXPECT_NEAR(lamp.x, turned ? 8000.5f : 8100.5f, 0.1f);
				EXPECT_NEAR(lamp.y, turned ? 4200.5f : 4000.5f, 0.1f);
				EXPECT_EQ(lamp.more >> 16, turned ? 16384u : 0u);
				EXPECT_NEAR(kind.fadeTo, turned ? 3000.0f : 1500.0f, 0.1f);
				EXPECT_EQ(kind.behind, 0.5f);
				const auto& head = lamps.heads[lamps.headOf[lamp.what & 0xFFFFu]];
				EXPECT_EQ(head.colour[0], 1.0f);
				EXPECT_EQ(head.colour[1], 0.5f);
				EXPECT_NEAR(head.strength, turned ? 1.6f : 0.8f, 1e-5f);
				EXPECT_EQ(head.size, turned ? 40.0f : 20.0f);
				continue;
			}
			EXPECT_EQ(kind.down, 1.0f);
			if (lamp.x < 50000.0f)
			{
				++overGround;
				EXPECT_NEAR(lamp.foot, lamp.x < 0.0f ? -100.0f : 64.0f, 0.5f);
				EXPECT_NEAR(High(lamp), lamp.x < 0.0f ? 300.0f : 136.0f, 0.5f);
			}
			else
				EXPECT_GT(High(lamp), 100.0f) << "over nothing";
		}
	}
	EXPECT_EQ(onPlants, 2u);
	EXPECT_EQ(overGround, 2u);
}
