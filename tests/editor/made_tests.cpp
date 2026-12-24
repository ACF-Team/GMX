#include "editor/files.h"
#include "editor/made.h"
#include "editor/map_file.h"
#include "editor/terrain.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

using namespace gmx::editor;
using gmx::math::Vector3d;

namespace
{
	std::string ReadAll(const std::filesystem::path& path)
	{
		std::ifstream file(path, std::ios::binary);
		return {std::istreambuf_iterator<char>(file), {}};
	}

	/// A map a program makes signs in, and what it takes to run it again
	class Making : public testing::Test
	{
	protected:
		void SetUp() override
		{
			const auto* test = testing::UnitTest::GetInstance()->current_test_info();
			folder = std::filesystem::temp_directory_path() / std::format("gmx_made_{}_{}", test->name(), Id::New().Text());
			std::filesystem::create_directories(folder);
			map = folder / "town.gmxmap";
			Section world;
			world.name = "world";
			world.values = {{"skyname", "sky_day01_01"}};
			world.sections = {{"group", {{"id", "7"}}, {}}};
			settings.sections = {world, {"georeference", {{"latitude", "33.5"}, {"scale", "1"}}, {}}};
			hand = Entity_("light", {100, 0, 0});
			objects.Put(hand);
		}
		void TearDown() override
		{
			std::error_code error;
			std::filesystem::remove_all(folder, error);
		}

		static ObjectPtr Entity_(std::string name, Vector3d at, Id folder = {})
		{
			auto object = std::make_shared<Object>();
			object->id = Id::New();
			object->folder = folder;
			object->placement.origin = at;
			object->entity = std::make_shared<const Entity>(Entity{std::move(name), {}, {}});
			return object;
		}

		/// As one does: from what it's shown, with these signs along x, each named by its text and in the folder Signs
		void Run(const std::vector<std::pair<int, std::string>>& signs, const std::string& more = {})
		{
			const auto vmf = folder / "work.vmf";
			ASSERT_TRUE(WriteForPrograms(objects, settings, vmf));
			auto text = ReadAll(vmf);
			const bool has = text.find("\"Signs\"") != std::string::npos;
			if (!has)
				text.insert(text.find('{') + 1, "\n\tvisgroup\n\t{\n\t\t\"name\" \"Signs\"\n\t\t\"visgroupid\" \"900\"\n\t}\n");
			for (int id = 1000; const auto& [x, name] : signs)
				text += std::format("entity\n{{\n\"id\" \"{}\"\n\"classname\" \"gmx_sign\"\n\"text\" \"{}\"\n\"origin\" \"{} 0 0\"\neditor\n{{\n\"visgroupid\" \"{}\"\n\"tag\" \"sign=stop\"\n}}\n}}\n", id++, name, x, has ? 1 : 900);
			text += more;
			const auto meshes = ReadAll(folder / "work.meshes");
			auto made = ImportMap(text, std::span(reinterpret_cast<const std::uint8_t*>(meshes.data()), meshes.size()));
			ASSERT_TRUE(made) << made.error();
			auto merged = MergeMade(objects, settings, record, std::move(*made), map);
			objects = std::move(merged.objects);
			settings = std::move(merged.settings);
			record = std::move(merged.made);
			put = merged.put;
			changed = merged.changed;
			deleted = merged.deleted;
		}

		std::string Signs() const
		{
			std::vector<std::pair<double, std::string>> all;
			objects.ForEach([&](const ObjectPtr& object) {
				if (!object->entity || object->entity->classname != "gmx_sign")
					return;
				const auto& folderOf = objects.Find(object->folder);
				EXPECT_TRUE(folderOf && folderOf->name == "Signs");
				for (const auto& [key, value] : object->entity->settings)
				{
					if (key == "text")
						all.emplace_back(object->placement.origin.x, value.Str());
				}
			});
			std::ranges::sort(all);
			std::string text;
			for (const auto& [x, name] : all)
				text += std::format("{}{}@{}", text.empty() ? "" : " ", name, x);
			return text;
		}
		ObjectPtr Sign(std::string_view name) const
		{
			ObjectPtr found;
			objects.ForEach([&](const ObjectPtr& object) {
				if (object->entity && std::ranges::any_of(object->entity->settings, [&](const auto& setting) { return setting.first == "text" && setting.second == name; }))
					found = object;
			});
			return found;
		}

		std::filesystem::path folder, map;
		Table objects;
		Section settings;
		Made record;
		ObjectPtr hand;
		std::size_t put = 0, changed = 0, deleted = 0;
	};
}

TEST_F(Making, PutsWhatsMadeInPlaceOfTheLastTime)
{
	Run({{10, "a"}, {20, "b"}});
	EXPECT_EQ(Signs(), "a@10 b@20");
	EXPECT_EQ(objects.Size(), 4u);
	EXPECT_EQ(objects.Find(hand->id), hand);
	const auto b = Sign("b");
	Run({{20, "b"}, {30, "c"}});
	EXPECT_EQ(Signs(), "b@20 c@30");
	EXPECT_EQ(Sign("b"), b);
	EXPECT_EQ(objects.Size(), 4u);
	EXPECT_EQ(changed + deleted, 0u);
	Run({});
	EXPECT_EQ(Signs(), "");
	EXPECT_EQ(objects.Find(hand->id), hand);
	// the world as it was, with nothing twice
	ASSERT_EQ(settings.sections.size(), 2u);
	EXPECT_EQ(settings.sections[0].sections.size(), 1u);
}

TEST_F(Making, LeavesWhatPeopleChangedAndDeleted)
{
	const std::vector<std::pair<int, std::string>> signs{{10, "a"}, {20, "b"}, {30, "c"}, {40, "d"}};
	Run(signs);
	auto moved = std::make_shared<Object>(*Sign("b"));
	moved->placement.origin.x = 25;
	objects.Put(moved);
	objects.Take(Sign("c")->id);
	const std::string is = "a@10 b@25 d@40";
	for (int i = 0; i < 3; ++i)
	{
		Run(signs);
		EXPECT_EQ(Signs(), is) << i;
		EXPECT_EQ(changed, i == 0 ? 1u : changed);
	}
	// it moved the one that was changed: both are there, as nobody can tell they're the same
	Run({{10, "a"}, {22, "b"}, {30, "c"}, {40, "d"}});
	EXPECT_EQ(Signs(), "a@10 b@22 b@25 d@40");
	// back as it's made, and out again
	Run(signs);
	EXPECT_EQ(Signs(), "a@10 b@20 b@25 d@40");
}

TEST_F(Making, FoldersInFoldersStay)
{
	auto over = std::make_shared<Object>();
	over->id = Id::New();
	over->name = "Town";
	auto in = std::make_shared<Object>();
	in->id = Id::New();
	in->name = "Signs";
	in->folder = over->id;
	objects.Put(over);
	objects.Put(in);
	const auto vmf = folder / "work.vmf";
	ASSERT_TRUE(WriteForPrograms(objects, settings, vmf));
	auto made = ImportMap(ReadAll(vmf), std::span<const std::uint8_t>());
	ASSERT_TRUE(made) << made.error();
	const auto merged = MergeMade(objects, settings, record, std::move(*made), map);
	EXPECT_EQ(merged.objects.Size(), 3u);
	EXPECT_EQ(merged.objects.Find(in->id)->folder, over->id);
}

TEST_F(Making, GroundComesBackAsItself)
{
	auto ground = std::make_shared<Object>(MakeGround(8192.0, 8192.0, 64.0, std::vector<std::string>{"nature/dirt", "nature/grass"}));
	ground->name = "Land";
	objects.Put(ground);
	Run({{10, "a"}});
	EXPECT_EQ(objects.Size(), 4u);
	EXPECT_EQ(objects.Find(ground->id), ground);

	// a program that raises it
	const auto vmf = folder / "work.vmf";
	ASSERT_TRUE(WriteForPrograms(objects, settings, vmf));
	const auto meshes = ReadAll(folder / "work.meshes");
	auto made = ImportMap(ReadAll(vmf), std::span(reinterpret_cast<const std::uint8_t*>(meshes.data()), meshes.size()));
	ASSERT_TRUE(made) << made.error();
	ObjectPtr theirs;
	made->objects.ForEach([&](const ObjectPtr& object) {
		if (std::holds_alternative<HeightmapPtr>(object->shape))
			theirs = object;
	});
	ASSERT_TRUE(theirs);
	auto raised = std::make_shared<Heightmap>(*std::get<HeightmapPtr>(theirs->shape));
	const std::vector<float> high(std::size_t(raised->grid.tilePoints) * raised->grid.tilePoints, 512.0f);
	raised->result.push_back(std::make_shared<const HeightTile>(HeightTile::Of(0, 0, 0, std::span(high).first(std::min<std::size_t>(high.size(), std::size_t(std::min(raised->grid.pointsX, raised->grid.tilePoints)) * std::min(raised->grid.pointsY, raised->grid.tilePoints))))));
	auto changedGround = std::make_shared<Object>(*theirs);
	changedGround->shape = HeightmapPtr(raised);
	made->objects.Put(changedGround);
	const auto merged = MergeMade(objects, settings, record, std::move(*made), map);
	const auto& is = merged.objects.Find(ground->id);
	ASSERT_TRUE(is);
	EXPECT_EQ(is->name, "Land");
	EXPECT_EQ(is->settings, ground->settings);
	EXPECT_EQ(std::get<HeightmapPtr>(is->shape)->result.size(), raised->result.size());
	EXPECT_EQ(std::get<HeightmapPtr>(is->shape)->layers.size(), std::get<HeightmapPtr>(ground->shape)->layers.size());
}

TEST_F(Making, TakenFromOneMapAndPutInAnother)
{
	objects.Put(std::make_shared<Object>(MakeGround(4096.0, 4096.0, 64.0, std::vector<std::string>{"nature/dirt"})));
	const auto vmf = folder / "work.vmf";
	ASSERT_TRUE(WriteForPrograms(objects, settings, vmf));
	auto import = [&] {
		const auto meshes = ReadAll(folder / "work.meshes");
		auto made = ImportMap(ReadAll(vmf), std::span(reinterpret_cast<const std::uint8_t*>(meshes.data()), meshes.size()));
		EXPECT_TRUE(made) << made.error();
		return std::move(*made);
	};
	const auto first = import();
	const auto other = folder / "other.gmxmap";
	const auto merged = MergeMade(first.objects, first.settings, MadeNow(first.objects, other, true), import(), other);
	EXPECT_EQ(merged.objects.Size(), 1u);
	EXPECT_EQ(merged.same, 1u);
	EXPECT_EQ(merged.gone, 0u);
}

TEST_F(Making, WhatPeopleKeepPointsAtWhatsMade)
{
	Run({{10, "a"}, {20, "b"}});
	// something by hand that names a sign
	auto line = std::make_shared<Object>(*Entity_("path", {0, 0, 0}));
	line->settings = std::make_shared<const Settings>(Settings{{"along", Sign("b")->id.Text()}, {"from", Sign("a")->id.Text()}});
	objects.Put(line);
	Run({{5, "z"}, {20, "b"}});
	const auto& now = *objects.Find(line->id)->settings;
	EXPECT_EQ(now[0].second, Sign("b")->id.Text());
	// what isn't made any more stays for it
	ASSERT_TRUE(Sign("a"));
	EXPECT_EQ(now[1].second, Sign("a")->id.Text());
	EXPECT_EQ(Signs(), "z@5 a@10 b@20");
}

TEST_F(Making, TheRecordComesBack)
{
	Run({{10, "a"}, {20, "b"}});
	MapFile file(map);
	ASSERT_TRUE(file.Save(objects, settings));
	ASSERT_TRUE(record.Write(map));
	const auto back = Made::Read(map);
	EXPECT_EQ(back.objects, record.objects);
	EXPECT_EQ(back.objects.size(), 2u);
	// the same from the map's own tags
	EXPECT_EQ(MadeNow(objects, map, false).objects, back.objects);
	EXPECT_EQ(MadeNow(objects, map, true).objects.size(), 3u);
	EXPECT_TRUE(Made::Read(folder / "none.gmxmap").objects.empty());
	// roads have the ways they're of
	auto road = std::make_shared<Object>(*Entity_("path", {0, 0, 0}));
	road->settings = std::make_shared<const Settings>(Settings{{"editor/tag", "highway=primary"}, {"editor/osmways", "123 456"}});
	auto with = objects;
	with.Put(road);
	EXPECT_EQ(MadeNow(with, map, false).objects.size(), 3u);
	// as they come out of the file
	auto opened = MapFile::Open(map);
	ASSERT_TRUE(opened) << opened.error();
	EXPECT_EQ(MadeNow(opened->objects, map, false).objects, back.objects);
}
