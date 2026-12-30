#include "gmx/level/level.h"

#include "editor/fgd.h"
#include "gmxc_lights.h"
#include "level/test_level.h"
#include "math/sdk_reference.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <sstream>
#include <string>
#include <vector>

using namespace gmx;

namespace
{
	using Values = std::map<std::string, std::string>;

	/// A map's entities, their numbers in order
	struct Entities
	{
		std::vector<Values> all;
		std::vector<gmxlights::OnModel> models;
		std::vector<std::string> unused;
		std::vector<std::string> strings;

		gmxlights::Lights Collect()
		{
			gmxlights::Map map;
			for (std::size_t i = 0; i < all.size(); ++i)
			{
				gmxlights::Placed at{i, {}, KeysOf(all[i])};
				PlaceOf(all[i], at.origin);
				if (std::string(at.keys("classname")).starts_with("light"))
					map.lights.push_back(at);
			}
			map.target = [this](const char* name, double (&origin)[3]) {
				for (const auto& entity : all)
				{
					if (entity.contains("targetname") && entity.at("targetname") == name)
					{
						PlaceOf(entity, origin);
						return true;
					}
				}
				return false;
			};
			map.string = [this](const std::string& text) {
				strings.push_back(text);
				return static_cast<std::uint32_t>(std::ranges::find(strings, text) - strings.begin());
			};
			map.models = models;
			map.unused = unused;
			return gmxlights::Collect(map);
		}

		static void PlaceOf(const Values& values, double (&origin)[3])
		{
			std::istringstream text(values.contains("origin") ? values.at("origin") : "0 0 0");
			text >> origin[0] >> origin[1] >> origin[2];
		}

		static gmxlights::Keys KeysOf(const Values& values)
		{
			return [&values](const char* key) {
				const auto at = values.find(key);
				return at == values.end() ? "" : at->second.c_str();
			};
		}
	};

	gmxmap::Light LightOf(const Values& values)
	{
		gmxmap::Light light;
		EXPECT_TRUE(gmxlights::LightOf(Entities::KeysOf(values), nullptr, light));
		return light;
	}

	/// How bright what faces it is that far off
	double BrightAt(const gmxmap::Light& light, double away)
	{
		return light.color[0] / (light.constant + away * (light.linear + away * light.quadratic));
	}
}

TEST(GmxLights, AsBrightAsVradHasThem)
{
	// 100 units off it's its colour times its brightness, whatever its falloff
	for (const char* falloff : {"_constant_attn", "_linear_attn", "_quadratic_attn"})
		EXPECT_NEAR(BrightAt(LightOf({{"classname", "light"}, {"_light", "255 128 0 510"}, {falloff, "3"}}), 100.0), 2.0, 1e-5) << falloff;
	const auto light = LightOf({{"classname", "light"}, {"_light", "255 128 0 510"}, {"_quadratic_attn", "1"}, {"_distance", "700"}});
	EXPECT_NEAR(BrightAt(light, 200.0), 0.5, 1e-5);
	EXPECT_NEAR(light.color[1] / light.color[0], std::pow(128.0 / 255.0, 2.2), 1e-6);
	EXPECT_EQ(light.color[2], 0.0f);
	EXPECT_EQ(light.distance, 700.0f);
	EXPECT_EQ(light.flags, 0u);
	EXPECT_EQ(light.name, gmxmap::NoIndex);
	// nothing said is the same everywhere
	EXPECT_NEAR(BrightAt(LightOf({{"classname", "light"}, {"_light", "255 255 255 255"}}), 5000.0), 1.0, 1e-6);
	// its HDR colour when it has one
	EXPECT_NEAR(BrightAt(LightOf({{"classname", "light"}, {"_light", "255 255 255 255"}, {"_lightHDR", "-1 -1 -1 1"}}), 100.0), 1.0, 1e-6);
	EXPECT_NEAR(BrightAt(LightOf({{"classname", "light"}, {"_light", "255 255 255 255"}, {"_lightHDR", "255 255 255 510"}, {"_lightscaleHDR", "0.7"}}), 100.0), 1.4, 1e-5);
	gmxmap::Light none;
	EXPECT_FALSE(gmxlights::LightOf(Entities::KeysOf({{"classname", "light"}, {"_light", "255 255 255 0"}}), nullptr, none));
	EXPECT_FALSE(gmxlights::LightOf(Entities::KeysOf({{"classname", "light"}}), nullptr, none));
}

TEST(GmxLights, FallsAsItsDistancesSay)
{
	for (const auto& [half, none] : {std::pair(200.0, 1000.0), std::pair(100.0, 110.0), std::pair(10.0, 5000.0)})
	{
		auto light = LightOf({{"classname", "light"}, {"_light", "255 255 255 255"}, {"_fifty_percent_distance", std::to_string(half)}, {"_zero_percent_distance", std::to_string(none)}});
		EXPECT_NEAR(BrightAt(light, half), 0.5, 1e-3) << half;
		float a = 0.0f, b = 0.0f, c = 0.0f;
		ASSERT_TRUE(sdk::SolveInverseQuadraticMonotonic(0.0f, 1.0f, static_cast<float>(half), 2.0f, static_cast<float>(none), 256.0f, a, b, c));
		const double scale = 2.0 / (c + half * (b + half * a));
		for (double away = 0.0; away <= none; away += none / 50.0)
			EXPECT_NEAR(light.constant + away * (light.linear + away * light.quadratic), scale * (c + away * (b + away * a)), 2e-2) << half << " at " << away;
	}
	const auto hard = LightOf({{"classname", "light"}, {"_light", "255 255 255 255"}, {"_fifty_percent_distance", "200"}, {"_zero_percent_distance", "1000"}, {"_hardfalloff", "1"}});
	EXPECT_EQ(hard.fadeFrom, 800.0f);
	EXPECT_EQ(hard.fadeTo, 1000.0f);
}

TEST(GmxLights, SpotsPointAndSpreadAsInVrad)
{
	const auto down = LightOf({{"classname", "light_spot"}, {"_light", "255 255 255 255"}, {"angles", "-90 0 0"}, {"pitch", "-90"}, {"_inner_cone", "30"}, {"_cone", "45"}, {"_exponent", "2"}});
	EXPECT_EQ(down.flags, gmxmap::LightIsSpot);
	EXPECT_NEAR(down.normal[2], -1.0f, 1e-6);
	EXPECT_NEAR(down.inner, std::cos(0.5235988), 1e-6);
	EXPECT_NEAR(down.outer, std::sqrt(0.5), 1e-6);
	EXPECT_EQ(down.exponent, 2.0f);
	// ten degrees when it says none, and never narrower than inside
	const auto bare = LightOf({{"classname", "light_spot"}, {"_light", "255 255 255 255"}, {"angles", "0 90 0"}});
	EXPECT_NEAR(bare.inner, std::cos(0.17453293), 1e-6);
	EXPECT_EQ(bare.inner, bare.outer);
	EXPECT_NEAR(bare.normal[1], 1.0f, 1e-6);
	EXPECT_EQ(LightOf({{"classname", "light_spot"}, {"_light", "255 255 255 255"}, {"_inner_cone", "180"}, {"_cone", "180"}}).flags, 0u);
	EXPECT_NEAR(LightOf({{"classname", "light_spot"}, {"_light", "255 255 255 255"}, {"_inner_cone", "120"}, {"_cone", "170"}}).inner, 0.0f, 1e-6);

	Entities map{.all = {
		{{"classname", "light_spot"}, {"origin", "100 0 500"}, {"_light", "255 255 255 255"}, {"target", "there"}, {"angles", "-90 0 0"}},
		{{"classname", "light_spot"}, {"origin", "0 0 0"}, {"_light", "255 255 255 255"}, {"target", "nowhere"}, {"angles", "-90 0 0"}},
		{{"classname", "info_target"}, {"targetname", "there"}, {"origin", "400 0 100"}},
	}};
	const auto lights = map.Collect();
	ASSERT_EQ(lights.lights.size(), 2u);
	EXPECT_NEAR(lights.lights[0].normal[0], 0.6f, 1e-6);
	EXPECT_NEAR(lights.lights[0].normal[2], -0.8f, 1e-6);
	EXPECT_NEAR(lights.lights[1].normal[2], -1.0f, 1e-6);
}

TEST(GmxLights, OneOfEachNameStays)
{
	const Values plain{{"classname", "light"}, {"_light", "255 255 255 255"}, {"_quadratic_attn", "1"}};
	auto with = [](Values values, const Values& more) {
		values.insert(more.begin(), more.end());
		return values;
	};
	Entities map{.all = {
		with(plain, {{"origin", "1 2 3"}}),
		with(plain, {{"origin", "4 5 6"}}),
		with(plain, {{"origin", "7 8 9"}, {"targetname", "hall"}, {"style", "32"}}),
		with(plain, {{"origin", "0 0 9"}, {"targetname", "yard"}, {"style", "33"}}),
		with(plain, {{"origin", "7 8 0"}, {"targetname", "hall"}, {"style", "32"}}),
		with(plain, {{"origin", "0 0 0"}, {"style", "10"}}),
		{{"classname", "light"}, {"_light", "0 0 0 255"}, {"targetname", "dark"}, {"style", "34"}},
	}};
	const auto lights = map.Collect();
	EXPECT_EQ(lights.places.size(), 6u);
	// two alike, the hall's two, the yard's, the flickering one, and the dark one for its name
	ASSERT_EQ(lights.lights.size(), 5u);
	EXPECT_EQ(map.strings[lights.lights[4].name], "dark");
	EXPECT_EQ(lights.lights[4].style, 34u);
	EXPECT_EQ(lights.places[1].light, 0u);
	EXPECT_EQ(lights.places[1].on, gmxmap::LightInWorld);
	EXPECT_EQ(lights.places[1].origin[2], 6.0);
	EXPECT_EQ(lights.places[2].light, lights.places[4].light);
	EXPECT_EQ(map.strings[lights.lights[lights.places[2].light].name], "hall");
	EXPECT_EQ(lights.lights[lights.places[2].light].style, 32u);
	EXPECT_EQ(lights.lights[lights.places[5].light].style, 10u);
	EXPECT_EQ(lights.gone, (std::vector<std::size_t>{0, 1, 2, 5}));
	EXPECT_EQ(lights.kept, (std::vector<std::size_t>{6, 4, 3}));
	EXPECT_TRUE(lights.missing.empty());
}

TEST(GmxLights, OnFoliage)
{
	Entities map{.all = {
		{{"classname", "light"}, {"_light", "255 200 100 255"}, {"origin", "9000 0 0"}, {"targetname", "lamp"}, {"style", "32"}, {"gmx_offset", "120 0 490"}, {"gmx_behind", "0.35"},
			{"gmx_size", "24"}, {"gmx_above", "0.2"}, {"gmx_seconds", "60"}},
		{{"classname", "light_spot"}, {"_light", "255 255 255 255"}, {"origin", "9000 0 0"}, {"targetname", "sign"}, {"style", "33"}, {"angles", "-90 0 0"}},
		{{"classname", "light"}, {"_light", "255 255 255 255"}, {"origin", "1 1 1"}, {"targetname", "door"}, {"style", "34"}},
		{{"classname", "light"}, {"_light", "255 255 255 255"}, {"origin", "1 1 1"}, {"targetname", "spare"}, {"style", "35"}},
	}, .models = {{{}, 400.0f}, {{"lamp", "sign"}, 512.0f}, {{"lamp", "nobody"}, 300.0f}}, .unused = {"spare"}};
	const auto lights = map.Collect();
	EXPECT_EQ(lights.missing, std::vector<std::string>{"nobody"});
	EXPECT_EQ(lights.kept.size(), 4u);
	// the door's in the world, two on the second model and one on the third. The spare one shines nowhere
	ASSERT_EQ(lights.places.size(), 4u);
	EXPECT_EQ(lights.places[0].on, gmxmap::LightInWorld);
	const auto& lamp = lights.places[1];
	EXPECT_EQ(lamp.on, gmxmap::LightOnFoliage);
	EXPECT_EQ(lamp.index, 1u);
	EXPECT_EQ(lamp.origin[0], 120.0);
	EXPECT_EQ(lamp.origin[2], 490.0);
	EXPECT_EQ(lights.places[2].origin[2], 512.0);
	EXPECT_EQ(lights.places[2].index, 1u);
	EXPECT_EQ(lights.places[3].index, 2u);
	EXPECT_EQ(lights.places[3].light, lamp.light);
	const auto& light = lights.lights[lamp.light];
	EXPECT_EQ(light.behind, 0.35f);
	EXPECT_EQ(light.size, 24.0f);
	EXPECT_EQ(light.above, 0.2f);
	EXPECT_EQ(light.seconds, 60.0f);
	EXPECT_EQ(light.normal[0], 1.0f);
	const auto& sign = lights.lights[lights.places[2].light];
	EXPECT_EQ(sign.behind, 1.0f);
	EXPECT_EQ(sign.size, 0.0f);
	EXPECT_EQ(sign.above, 1.0f);
	EXPECT_EQ(sign.seconds, 0.0f);
}

TEST(GmxLights, TheFgdHasTheirKeys)
{
	std::ifstream file(std::filesystem::path(GMX_SOURCE_DIR) / "src/hammer/gmx.fgd", std::ios::binary);
	editor::Fgd fgd;
	fgd.Read("base.fgd", "@BaseClass = Targetname [ targetname(target_source) : \"Name\" ]\n@BaseClass = Angles [ angles(angle) : \"Angles\" ]\n@BaseClass = Light [ _light(color255) : \"Light\" ]");
	fgd.Read("gmx.fgd", std::string(std::istreambuf_iterator<char>(file), {}));
	for (const char* name : {"light", "light_spot"})
	{
		const auto* light = fgd.Find(name);
		ASSERT_TRUE(light);
		Values bare{{"classname", name}, {"_light", "255 255 255 255"}}, filled = bare;
		std::vector<std::string> own;
		for (const auto& key : light->keys)
		{
			if (!key.name.starts_with("gmx_"))
				continue;
			own.push_back(key.name);
			filled[key.name] = key.fallback;
		}
		EXPECT_EQ(own, (std::vector<std::string>{"gmx_offset", "gmx_behind", "gmx_size", "gmx_above", "gmx_seconds"}));
		EXPECT_TRUE(std::ranges::any_of(light->keys, [](const auto& key) { return key.name == "_light"; }));
		// it says what a light without them has
		const auto a = LightOf(bare), b = LightOf(filled);
		EXPECT_EQ(std::memcmp(&a, &b, sizeof(a)), 0) << name;
	}
	EXPECT_TRUE(std::ranges::any_of(fgd.Find("gmx_foliage")->keys, [](const auto& key) { return key.name == "lights"; }));
}

namespace
{
	gmxmap::Map LitMap()
	{
		auto map = level::test::MakeMap();
		gmxmap::Model model{};
		model.meshFirst = model.meshCount = 0;
		map.lumps[gmxmap::ModelsLump].data = gmxmap::BytesOf(std::vector<gmxmap::Model>{model});
		map.lumps[gmxmap::FoliageModelsLump].data = gmxmap::BytesOf(std::vector<gmxmap::FoliageModel>{{0, 0}});
		gmxmap::Light light{};
		light.color[0] = 1.0f;
		light.constant = 1.0f;
		light.name = 0;
		light.style = 63;
		map.lumps[gmxmap::LightsLump].data = gmxmap::BytesOf(std::vector<gmxmap::Light>{light});
		map.lumps[gmxmap::LightPlacesLump].data = gmxmap::BytesOf(std::vector<gmxmap::LightPlace>{{{1.0, 2.0, 3.0}, 0, gmxmap::LightInWorld, 0, 0}, {{0.0, 0.0, 9.0}, 0, gmxmap::LightOnFoliage, 0, 0}});
		return map;
	}

	bool Loads(gmxmap::Map map) { return level::Level::Load("test", std::move(map)).has_value(); }

	template <class T, class Change>
	gmxmap::Map With(int lump, Change&& change)
	{
		auto map = LitMap();
		auto records = gmxmap::RecordsOf<T>(map.lumps[static_cast<std::size_t>(lump)].data);
		change(records.back());
		map.lumps[static_cast<std::size_t>(lump)].data = gmxmap::BytesOf(records);
		return map;
	}
}

TEST(GmxLights, LevelHasThem)
{
	const auto loaded = level::Level::Load("test", LitMap());
	ASSERT_TRUE(loaded) << loaded.error();
	ASSERT_EQ((*loaded)->lights.size(), 1u);
	EXPECT_EQ((*loaded)->lights[0].style, 63u);
	ASSERT_EQ((*loaded)->lightPlaces.size(), 2u);
	EXPECT_EQ((*loaded)->lightPlaces[1].origin[2], 9.0);
	// a map from before them
	const auto older = level::Level::Load("test", level::test::MakeMap());
	ASSERT_TRUE(older) << older.error();
	EXPECT_TRUE((*older)->lights.empty() && (*older)->lightPlaces.empty());
}

TEST(GmxLights, BrokenOnesDontLoad)
{
	constexpr float Nan = std::numeric_limits<float>::quiet_NaN(), Endless = std::numeric_limits<float>::infinity();
	auto light = [](auto&& change) { return Loads(With<gmxmap::Light>(gmxmap::LightsLump, change)); };
	auto place = [](auto&& change) { return Loads(With<gmxmap::LightPlace>(gmxmap::LightPlacesLump, change)); };
	EXPECT_TRUE(light([](gmxmap::Light& l) { l.name = gmxmap::NoIndex; }));
	EXPECT_FALSE(light([](gmxmap::Light& l) { l.name = 1000; }));
	EXPECT_FALSE(light([](gmxmap::Light& l) { l.style = 64; }));
	EXPECT_FALSE(light([](gmxmap::Light& l) { l.color[1] = -1.0f; }));
	EXPECT_FALSE(light([](gmxmap::Light& l) { l.color[0] = Endless; }));
	EXPECT_FALSE(light([](gmxmap::Light& l) { l.seconds = Nan; }));
	EXPECT_FALSE(light([](gmxmap::Light& l) { l.quadratic = Nan; }));
	EXPECT_FALSE(place([](gmxmap::LightPlace& p) { p.light = 1; }));
	EXPECT_FALSE(place([](gmxmap::LightPlace& p) { p.index = 1; }));
	EXPECT_FALSE(place([](gmxmap::LightPlace& p) { p.origin[1] = Nan; }));
	// one on something else than what there is stands nowhere
	EXPECT_TRUE(place([](gmxmap::LightPlace& p) { p.on = 7, p.index = 1000; }));
	for (const int lump : {gmxmap::LightsLump, gmxmap::LightPlacesLump})
	{
		auto map = LitMap();
		map.lumps[static_cast<std::size_t>(lump)].data.pop_back();
		EXPECT_FALSE(Loads(std::move(map))) << lump;
	}
}
