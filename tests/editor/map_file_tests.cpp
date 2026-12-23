#include "editor/map_file.h"

#include "editor/files.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <limits>
#include <map>
#include <random>

using namespace gmx::editor;
namespace fs = std::filesystem;

namespace
{
	class EditorMapFile : public testing::Test
	{
	protected:
		EditorMapFile()
		{
			auto* test = testing::UnitTest::GetInstance()->current_test_info();
			folder = fs::temp_directory_path() / ("gmx_editor_" + std::string(test->name()) + Id::New().Text());
			fs::create_directories(folder);
			path = folder / "town.gmxmap";
		}
		~EditorMapFile() override
		{
			std::error_code ignored;
			fs::remove_all(folder, ignored);
		}

		std::map<std::string, std::string> Files() const
		{
			std::map<std::string, std::string> files;
			for (auto& entry : fs::recursive_directory_iterator(folder))
			{
				if (entry.is_regular_file())
					files[TextOf(entry.path().lexically_relative(folder))] = ReadFile(entry.path());
			}
			return files;
		}

		fs::path folder;
		fs::path path;
	};

	hammermesh::MeshData Sheet(int side, std::mt19937& random)
	{
		hammermesh::MeshData mesh;
		mesh.materials = {"brick/brickwall003a", "a name with \"quotes\" and \\"};
		std::uniform_real_distribution<double> anywhere(-1e10, 1e10);
		for (int i = 0; i < side * side; ++i)
			mesh.positions.push_back({anywhere(random), anywhere(random), 1.0 / 3.0 * i});
		for (int y = 0; y + 1 < side; ++y)
		{
			for (int x = 0; x + 1 < side; ++x)
			{
				auto corner = static_cast<std::uint32_t>(y * side + x), up = corner + static_cast<std::uint32_t>(side);
				mesh.faceFirst.push_back(mesh.CornerCount());
				mesh.faceSize.push_back(4);
				for (auto v : {corner, up, up + 1, corner + 1})
					mesh.cornerVerts.push_back(v);
			}
		}
		for (std::uint32_t f = 0; f < mesh.FaceCount(); f += 3)
			mesh.SetMaterial(f, 1);
		for (std::uint32_t c = 0; c < mesh.CornerCount(); c += 5)
			mesh.SetUv(c, {0.1f * static_cast<float>(c), -1e-7f});
		mesh.SetColour(0, {{1, 2, 3, 4}});
		mesh.groups.push_back({"bend", {}});
		mesh.groups.push_back({"none", {}});
		mesh.SetWeight(mesh.groups[0], 1, 0.7f);
		hammermesh::RebuildEdges(mesh);
		return mesh;
	}

	bool Same(const hammermesh::MeshData& a, const hammermesh::MeshData& b)
	{
		if (a.groups.size() != b.groups.size())
			return false;
		for (std::size_t i = 0; i < a.groups.size(); ++i)
		{
			if (a.groups[i].name != b.groups[i].name || a.groups[i].weights != b.groups[i].weights)
				return false;
		}
		return a.materials == b.materials && a.positions == b.positions && a.edges == b.edges && a.faceFirst == b.faceFirst &&
			a.faceSize == b.faceSize && a.cornerVerts == b.cornerVerts && a.cornerEdges == b.cornerEdges && a.colours == b.colours &&
			a.blends == b.blends && a.faceMaterials == b.faceMaterials && a.faceMappings == b.faceMappings && a.uvs == b.uvs &&
			a.defaultMapping == b.defaultMapping;
	}

	template <class T>
	bool SameBytes(const std::vector<T>& a, const std::vector<T>& b)
	{
		return a.size() == b.size() && (a.empty() || !std::memcmp(a.data(), b.data(), a.size() * sizeof(T)));
	}

	bool SameTiles(const std::vector<HeightTilePtr>& a, const std::vector<HeightTilePtr>& b)
	{
		return std::ranges::equal(a, b, [](const HeightTilePtr& x, const HeightTilePtr& y) {
			return x->x == y->x && x->y == y->y && x->channel == y->channel && SameBytes(x->values, y->values);
		});
	}

	bool Same(const Object& a, const Object& b)
	{
		auto same = [](const auto& x, const auto& y) { return x && y ? *x == *y : !x == !y; };
		if (a.id != b.id || a.folder != b.folder || a.name != b.name || a.placement != b.placement || a.hidden != b.hidden || a.locked != b.locked ||
			!same(a.entity, b.entity) || !same(a.settings, b.settings) || a.shape.index() != b.shape.index())
			return false;
		return std::visit([&]<class T>(const T& x) {
			if constexpr (std::is_same_v<T, std::monostate>)
				return true;
			else
			{
				const auto& y = std::get<T>(b.shape);
				if constexpr (std::is_same_v<T, MeshPtr>)
					return Same(*x, *y);
				else if constexpr (std::is_same_v<T, CurvePtr>)
					return x->materials == y->materials && SameBytes(x->splines, y->splines) && SameBytes(x->points, y->points);
				else if constexpr (std::is_same_v<T, HeightmapPtr>)
				{
					if (std::memcmp(&x->grid, &y->grid, sizeof(x->grid)) || x->layers.size() != y->layers.size())
						return false;
					for (std::size_t i = 0; i < x->layers.size(); ++i)
					{
						if (x->layers[i].settings != y->layers[i].settings || !SameTiles(x->layers[i].tiles, y->layers[i].tiles))
							return false;
					}
					return SameTiles(x->result, y->result);
				}
				else if constexpr (std::is_same_v<T, BuildingsPtr>)
					return Same(x->outlines, y->outlines) && x->values.styles == y->values.styles && SameBytes(x->values.faces, y->values.faces);
				else if constexpr (std::is_same_v<T, PlantsPtr>)
					return std::ranges::equal(x->origin, y->origin) && x->kinds == y->kinds && SameBytes(x->points, y->points);
				else
					return x->model == y->model && x->skin == y->skin && x->solid == y->solid && x->shadows == y->shadows && x->fadeMin == y->fadeMin &&
						x->fadeMax == y->fadeMax && SameBytes(x->instances, y->instances);
			}
		}, a.shape);
	}

	void ExpectSame(const Table& a, const Table& b)
	{
		EXPECT_EQ(a.Size(), b.Size());
		a.ForEach([&](const ObjectPtr& object) {
			const auto& other = b.Find(object->id);
			ASSERT_TRUE(other) << object->name.Str();
			EXPECT_TRUE(Same(*object, *other)) << object->name.Str();
		});
	}

	// one of everything, small and big
	std::vector<Object> Everything(std::mt19937& random)
	{
		std::vector<Object> objects;
		auto add = [&](std::string name) -> Object& {
			auto& object = objects.emplace_back();
			object.id = Id::New();
			object.name = name;
			return object;
		};
		add("folder");
		{
			auto& object = add("door \"two\"\n\ttabbed \\ ");
			object.folder = objects[0].id;
			object.placement = {{-144.1, 1e10 + 1.0 / 3.0, 5e-324}, {-90, 0.1, 360}, {1, -2, 0.5}};
			object.hidden = object.locked = true;
			object.entity = std::make_shared<const Entity>(Entity{"func_door",
				{{"speed", "100"}, {"output", "a key, not an output"}, {"", ""}, {"two words", "\xC3\xA9"}, {"speed", "200"}},
				{{"OnFullyOpen", "awning_light", "TurnOn", "", 0.0, -1}, {"OnFullyClosed", "", "Fire User", "a b", 1.5, 1}, {"OnOpen", "x", "y", "", 0.0, 3}}});
			object.settings = std::make_shared<const Settings>(Settings{{"collision", "full"}, {"junctions.corner", "6"}});
		}
		add("empty entity").entity = std::make_shared<const Entity>(Entity{"info_null", {}, {}});
		add("small mesh").shape = std::make_shared<const hammermesh::MeshData>(Sheet(5, random));
		add("big mesh").shape = std::make_shared<const hammermesh::MeshData>(Sheet(300, random));
		add("empty mesh").shape = std::make_shared<const hammermesh::MeshData>();
		for (int points : {3, 3000})
		{
			hammermesh::CurveData curve;
			curve.materials = {"road"};
			curve.splines = {{0, static_cast<std::uint32_t>(points), hammermesh::BezierSpline, 1, 0, 12}};
			for (int i = 0; i < points; ++i)
			{
				hammermesh::CurvePoint point{};
				point.position[0] = i * 0.1;
				point.position[2] = -0.0;
				point.radius = 1.0f;
				if (i % 3 == 0)
					point.handles[1][2] = -i / 7.0;
				else
				{
					for (auto& handle : point.handles)
						std::memcpy(handle, point.position, sizeof(handle));
				}
				if (i % 4 == 0)
					point.handleTypes[1] = 2, point.tilt = 0.1f;
				curve.points.push_back(point);
			}
			add("curve").shape = std::make_shared<const hammermesh::CurveData>(std::move(curve));
		}
		{
			Heightmap heightmap;
			heightmap.grid = {300, 257, 256, 0};
			auto tile = [&](std::uint32_t x, std::uint32_t y, std::uint32_t count, std::uint16_t channel) {
				auto made = std::make_shared<hammermesh::HeightTile>();
				made->x = x, made->y = y, made->channel = channel;
				for (std::uint32_t i = 0; i < count; ++i)
					made->values.push_back(static_cast<float>(random()) * 1e-3f);
				return HeightTilePtr(made);
			};
			heightmap.layers = {{{{"kind", "noise"}}, {tile(1, 1, 44, 0)}}, {}};
			heightmap.result = {tile(0, 0, 65536, 0), tile(1, 0, 44 * 256, 0x101)};
			add("ground").shape = std::make_shared<const Heightmap>(std::move(heightmap));
		}
		{
			Buildings buildings;
			buildings.outlines = Sheet(4, random);
			buildings.values.styles = {"brick", "glass"};
			for (std::uint32_t f = 0; f < buildings.outlines.FaceCount(); ++f)
				buildings.values.faces.push_back({100.5f, static_cast<std::uint16_t>(f % 2), 1, 0, random()});
			add("block").shape = std::make_shared<const Buildings>(std::move(buildings));
		}
		{
			hammermesh::MeshFoliage plants;
			plants.origin[1] = 1.0 / 3.0;
			plants.kinds = {"palm"};
			plants.points.assign(5000, {{1.5f, 2.25f, -0.1f}, 300.0f, 0, 65535});
			add("trees").shape = std::make_shared<const hammermesh::MeshFoliage>(std::move(plants));
		}
		{
			hammermesh::MeshInstancing copies;
			copies.model = "models/props c17/barrel.mdl";
			copies.solid = false;
			copies.instances = {{{1, 2, 3}, {4, 5, 6}, 0.5f}};
			add("barrels").shape = std::make_shared<const hammermesh::MeshInstancing>(std::move(copies));
		}
		return objects;
	}

	Object Box(std::string name)
	{
		Object object;
		object.id = Id::New();
		object.name = name;
		return object;
	}

	MapFile::Opened Open(const fs::path& path)
	{
		auto opened = MapFile::Open(path);
		if (!opened)
			throw std::runtime_error(opened.error());
		return std::move(*opened);
	}
}

TEST_F(EditorMapFile, EverythingComesBack)
{
	std::mt19937 random(1);
	Document document;
	document.Do("Add", [&](auto& draft) {
		for (auto& object : Everything(random))
			draft.Put(std::move(object));
	});
	Section settings{"", {{"skyname", "sky_day02_01"}, {"section", "a key"}}, {{"rule", {{"width", "18"}}, {{"inner one", {{"a", ""}}, {}}}}, {"rule", {}, {}}}};
	MapFile file(path);
	auto saved = file.Save(document.Objects(), settings);
	ASSERT_TRUE(saved) << saved.error();

	auto opened = Open(path);
	ExpectSame(document.Objects(), opened.objects);
	EXPECT_EQ(opened.settings, settings);
	EXPECT_TRUE(opened.warnings.empty());

	// the same text again, byte for byte
	auto before = Files();
	MapFile second(folder / "town2.gmxmap");
	ASSERT_TRUE(second.Save(opened.objects, opened.settings));
	auto after = Files();
	for (const auto& [name, bytes] : before)
	{
		auto twin = name;
		twin.replace(0, 4, "town2");
		EXPECT_EQ(after[twin], bytes) << name;
	}
}

TEST_F(EditorMapFile, SavingWritesOnlyWhatChanged)
{
	std::vector<Id> ids;
	Document document;
	document.Do("Add", [&](auto& draft) {
		for (int i = 0; i < 20000; ++i)
		{
			auto box = Box("box");
			ids.push_back(box.id);
			draft.Put(std::move(box));
		}
	});
	MapFile file(path);
	auto saved = file.Save(document.Objects(), {});
	ASSERT_TRUE(saved) << saved.error();
	EXPECT_GT(saved->files, 50u);
	EXPECT_EQ(file.Save(document.Objects(), {})->files, 0u);

	auto before = Files();
	document.Do("Change", [&](auto& draft) {
		auto box = *draft.Find(ids[5]);
		box.name = "crate";
		draft.Put(std::move(box));
	});
	EXPECT_EQ(file.Save(document.Objects(), {})->files, 1u);
	int different = 0;
	for (const auto& [name, bytes] : Files())
		different += before[name] != bytes;
	EXPECT_EQ(different, 1);
	ExpectSame(document.Objects(), Open(path).objects);
}

TEST_F(EditorMapFile, ABigMeshKeepsTheBlocksThatStayed)
{
	std::mt19937 random(2);
	Document document;
	auto big = Box("big");
	big.shape = std::make_shared<const hammermesh::MeshData>(Sheet(500, random));
	document.Do("Add", [&](auto& draft) { draft.Put(big); });
	MapFile file(path);
	ASSERT_TRUE(file.Save(document.Objects(), {}));
	auto before = Files();
	document.Do("Move a vertex", [&](auto& draft) {
		auto object = *draft.Find(big.id);
		auto mesh = *std::get<MeshPtr>(object.shape);
		mesh.positions.Set(7, {1, 2, 3});
		object.shape = std::make_shared<const hammermesh::MeshData>(std::move(mesh));
		draft.Put(std::move(object));
	});
	ASSERT_TRUE(file.Save(document.Objects(), {}));
	auto after = Files();
	int made = 0, gone = 0;
	for (const auto& [name, bytes] : after)
		made += name.find("data") != std::string::npos && !before.contains(name);
	for (const auto& [name, bytes] : before)
		gone += !after.contains(name);
	EXPECT_EQ(made, 1);
	EXPECT_EQ(gone, 1);
	ExpectSame(document.Objects(), Open(path).objects);
}

// Random edits saved now and then, with objects coming and going far enough for the files to be split and joined
TEST_F(EditorMapFile, RandomEditsAndSaves)
{
	std::mt19937 random(3);
	Document document;
	auto file = std::make_unique<MapFile>(path);
	std::vector<Id> ids;
	for (int round = 0; round < 40; ++round)
	{
		const bool grows = round / 10 % 2 == 0;
		document.Do("Edit", [&](auto& draft) {
			for (int i = 0; i < 300; ++i)
			{
				if (grows || ids.empty())
				{
					auto box = Box(std::to_string(random()));
					ids.push_back(box.id);
					draft.Put(std::move(box));
				}
				else
				{
					auto place = random() % ids.size();
					draft.Remove(ids[place]);
					ids.erase(ids.begin() + static_cast<std::ptrdiff_t>(place));
				}
			}
		});
		if (random() % 3 == 0)
			document.Undo();
		if (random() % 2)
			continue;
		auto saved = file->Save(document.Objects(), {});
		ASSERT_TRUE(saved) << saved.error();
		auto opened = Open(path);
		ExpectSame(document.Objects(), opened.objects);
		EXPECT_TRUE(opened.warnings.empty());
		if (random() % 2)
			file = std::move(opened.file);
	}
}

TEST_F(EditorMapFile, AutosaveHasWhatWasDoneSince)
{
	std::mt19937 random(4);
	Document document;
	auto file = std::make_unique<MapFile>(path);
	auto objects = Everything(random);
	document.Do("Add", [&](auto& draft) { draft.Put(objects[0]); });
	ASSERT_TRUE(file->Save(document.Objects(), {}));
	document.Watch([&](const Edit& edit) { EXPECT_TRUE(file->Record(edit)); });
	document.Do("Add all", [&](auto& draft) {
		for (std::size_t i = 1; i < objects.size(); ++i)
			draft.Put(objects[i]);
	});
	document.Do("Delete \"two\"", [&](auto& draft) { draft.Remove(objects[3].id); });
	document.Undo();
	document.Do("Delete", [&](auto& draft) { draft.Remove(objects[0].id); });

	auto replay = [&](MapFile::Opened& opened) {
		Document again(opened.objects);
		for (auto& edit : opened.unsaved)
		{
			again.Do(edit.name, [&](auto& draft) {
				for (auto id : edit.gone)
					draft.Remove(id);
				for (auto& object : edit.put)
					draft.Put(object);
			});
		}
		return again;
	};
	auto opened = Open(path);
	EXPECT_EQ(opened.objects.Size(), 1u);
	EXPECT_EQ(opened.unsaved.size(), 4u);
	EXPECT_EQ(opened.unsaved[1].name, "Delete \"two\"");
	ExpectSame(document.Objects(), replay(opened).Objects());

	// cut off anywhere, it's what was whole before that
	auto autosave = folder / "town" / "autosave";
	auto bytes = ReadFile(autosave);
	for (std::size_t length : {bytes.size() - 1, bytes.size() / 2, std::size_t(50), std::size_t(3), std::size_t(0)})
	{
		WriteFile(autosave, std::string_view(bytes).substr(0, length));
		EXPECT_LT(Open(path).unsaved.size(), 4u);
	}
	WriteFile(autosave, bytes);

	// saved, it's empty and nothing's left of what only it had
	ASSERT_TRUE(file->Save(document.Objects(), {}));
	opened = Open(path);
	EXPECT_TRUE(opened.unsaved.empty());
	ExpectSame(document.Objects(), opened.objects);
}

// A save stopped at each file it touches
TEST_F(EditorMapFile, AStoppedSaveIsTheOldMapOrTheNewOne)
{
	Document document;
	std::vector<Id> ids;
	document.Do("Add", [&](auto& draft) {
		for (int i = 0; i < 2000; ++i)
		{
			auto box = Box("old");
			ids.push_back(box.id);
			draft.Put(std::move(box));
		}
	});
	MapFile file(path);
	ASSERT_TRUE(file.Save(document.Objects(), {}));
	auto old = document.Objects();
	auto oldFiles = Files();
	document.Do("Change", [&](auto& draft) {
		for (auto id : ids)
		{
			auto box = *draft.Find(id);
			box.name = "new";
			draft.Put(std::move(box));
		}
	});
	ASSERT_TRUE(file.Save(document.Objects(), {{}, {{"a", "b"}}, {}}));
	auto newFiles = Files();

	std::vector<std::string> changed;
	for (const auto& [name, bytes] : newFiles)
	{
		if (oldFiles[name] != bytes)
			changed.push_back(name);
	}
	ASSERT_GT(changed.size(), 4u);
	auto lay = [&](const std::map<std::string, std::string>& files) {
		fs::remove_all(folder);
		for (const auto& [name, bytes] : files)
		{
			fs::create_directories((folder / name).parent_path());
			WriteFile(folder / name, bytes);
		}
	};
	// while the new ones are written
	auto files = oldFiles;
	for (std::size_t i = 0; i < changed.size(); ++i)
		files[changed[i] + ".new"] = newFiles[changed[i]].substr(0, i % 2 ? std::string::npos : 10);
	lay(files);
	ExpectSame(old, Open(path).objects);
	// while they take their places
	std::string list;
	for (const auto& name : changed)
		list += "write " + (name == "town.gmxmap" ? "\"\"" : fs::path(name).filename().string()) + "\n";
	for (std::size_t moved = 0; moved <= changed.size(); moved += 3)
	{
		files = oldFiles;
		files["town/saving"] = list + "end\n";
		for (std::size_t i = 0; i < changed.size(); ++i)
			files[changed[i] + (i < moved ? "" : ".new")] = newFiles[changed[i]];
		lay(files);
		auto opened = Open(path);
		ExpectSame(document.Objects(), opened.objects);
		EXPECT_EQ(opened.settings.values.size(), 1u);
		EXPECT_FALSE(fs::exists(folder / "town" / "saving"));
	}
}

TEST_F(EditorMapFile, WhatAMergeCanLeave)
{
	Document document;
	auto a = Box("a"), b = Box("b");
	document.Do("Add", [&](auto& draft) { draft.Put(a), draft.Put(b); });
	MapFile file(path);
	ASSERT_TRUE(file.Save(document.Objects(), {}));
	auto objects = folder / "town" / "objects" / "0.txt";
	auto text = ReadFile(objects);

	// twice, out of order, and with a checkout's line ends
	WriteFile(objects, text + text);
	auto opened = Open(path);
	EXPECT_EQ(opened.objects.Size(), 2u);
	EXPECT_EQ(opened.warnings.size(), 2u);
	ASSERT_TRUE(opened.file->Save(opened.objects, {}));
	EXPECT_EQ(ReadFile(objects), text);

	std::string lines;
	for (char c : text)
		lines += c == '\n' ? std::string("\r\n") : std::string(1, c);
	WriteFile(objects, lines);
	EXPECT_EQ(Open(path).objects.Size(), 2u);

	WriteFile(objects, "<<<<<<< HEAD\n" + text + "=======\n" + text + ">>>>>>> other\n");
	auto broken = MapFile::Open(path);
	ASSERT_FALSE(broken);
	EXPECT_NE(broken.error().find("0.txt, line 1: an unfinished merge"), std::string::npos) << broken.error();
}

// Broken files give an error or a map, never a crash
TEST_F(EditorMapFile, BrokenFiles)
{
	std::mt19937 random(6);
	Document document;
	document.Do("Add", [&](auto& draft) {
		for (auto& object : Everything(random))
			draft.Put(std::move(object));
	});
	MapFile file(path);
	ASSERT_TRUE(file.Save(document.Objects(), {{}, {{"a", "b"}}, {}}));
	auto files = Files();
	std::vector<std::string> names;
	for (const auto& [name, bytes] : files)
	{
		if (!name.ends_with(".gitignore") && !name.ends_with(".gitattributes"))
			names.push_back(name);
	}
	int refused = 0;
	for (int i = 0; i < 150; ++i)
	{
		const auto& name = names[i % 3 ? random() % names.size() : (i / 3) % 2];
		auto bytes = files[name];
		switch (random() % 4)
		{
		case 0: bytes.resize(random() % bytes.size()); break;
		case 1: bytes[random() % bytes.size()] = static_cast<char>(random()); break;
		case 2: bytes[random() % bytes.size()] = "0123456789\t\n \"\\-"[random() % 16]; break;
		default: bytes.erase(random() % bytes.size(), 1 + random() % 40);
		}
		WriteFile(folder / name, bytes);
		refused += !MapFile::Open(path);
		WriteFile(folder / name, files[name]);
	}
	EXPECT_GT(refused, 40);
	EXPECT_TRUE(MapFile::Open(path));
	fs::remove(folder / names.front());
	EXPECT_FALSE(MapFile::Open(path / "nothing.gmxmap"));
}
