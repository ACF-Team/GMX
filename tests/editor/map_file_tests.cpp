#include "editor/map_file.h"

#include "editor/files.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <fstream>
#include <limits>
#include <map>
#include <random>
#include <thread>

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
			beforeFileChange = nullptr;
			std::error_code ignored;
			fs::remove_all(folder, ignored);
		}

		std::map<std::string, std::string> Files() const
		{
			std::map<std::string, std::string> files;
			for (auto& entry : fs::recursive_directory_iterator(folder))
			{
				if (entry.is_regular_file())
					files[entry.path().lexically_relative(folder).generic_string()] = ReadFile(entry.path());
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
			return *x == *y;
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
					return x->materials == y->materials && SameBytes(x->splines, y->splines) && SameBytes(x->points.ToVector(), y->points.ToVector());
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
			add("curve").shape = std::make_shared<const Curve>(std::move(curve));
		}
		{
			Heightmap heightmap;
			heightmap.grid = {300, 257, 256, 0};
			auto tile = [&](std::uint32_t x, std::uint32_t y, std::uint32_t count, std::uint16_t channel) {
				std::vector<float> values;
				for (std::uint32_t i = 0; i < count; ++i)
					values.push_back(static_cast<float>(random()) * 1e-3f);
				return std::make_shared<const HeightTile>(HeightTile::Of(x, y, channel, values));
			};
			heightmap.layers = {{{{"kind", "noise"}}, {tile(1, 1, 44, 0)}}, {}};
			heightmap.result = {tile(0, 0, 65536, 0), tile(1, 0, 44 * 256, 0x101)};
			add("ground").shape = std::make_shared<const Heightmap>(std::move(heightmap));
		}
		{
			Buildings buildings;
			buildings.outlines = Sheet(4, random);
			buildings.outlines.edges.clear();
			buildings.outlines.cornerEdges.clear();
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

	MapFile::Opened Open(const fs::path& path, MapFile::For what = MapFile::For::Reading)
	{
		auto opened = MapFile::Open(path, what);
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

TEST_F(EditorMapFile, LooseEdgesComeBack)
{
	const auto ends = [](const hammermesh::MeshData& mesh) {
		std::vector<std::pair<std::uint32_t, std::uint32_t>> all;
		for (const auto& edge : mesh.edges.ToVector())
			all.emplace_back(edge.a, edge.b);
		std::ranges::sort(all);
		return all;
	};
	std::mt19937 random(5);
	std::map<Id, std::shared_ptr<const hammermesh::MeshData>> meshes;
	Table table;
	auto add = [&](hammermesh::MeshData mesh) {
		Object object;
		object.id = Id::New();
		meshes[object.id] = std::make_shared<const hammermesh::MeshData>(std::move(mesh));
		object.shape = meshes[object.id];
		table.Put(std::make_shared<const Object>(std::move(object)));
		return object.id;
	};
	const auto closed = add(Sheet(4, random));
	// lines in the text, a packed word and a block
	for (int side : {4, 90, 300})
	{
		auto mesh = Sheet(side, random);
		hammermesh::RebuildEdges(mesh);
		const auto vertices = mesh.VertexCount();
		for (std::uint32_t v = side * 2u; v < vertices; v += 2)
			mesh.edges.push_back({v - side * 2u, v});
		// the first face gone but for its edges, with its corners still between the others
		auto apart = mesh;
		apart.faceFirst.clear();
		apart.faceSize.clear();
		for (std::uint32_t f = 1; f < mesh.FaceCount(); ++f)
		{
			apart.faceFirst.push_back(mesh.faceFirst[f]);
			apart.faceSize.push_back(mesh.faceSize[f]);
		}
		apart.faceMaterials.clear();
		add(std::move(mesh));
		add(std::move(apart));
	}
	// no faces at all
	hammermesh::MeshData wire;
	for (int i = 0; i < 5; ++i)
		wire.positions.push_back({i * 1.0, 0.0, 0.0});
	for (std::uint32_t i = 0; i < 4; ++i)
		wire.edges.push_back({i, i + 1});
	add(std::move(wire));

	MapFile file(path);
	ASSERT_TRUE(file.Save(table, {}));
	const auto files = Files();
	auto opened = MapFile::Open(path);
	ASSERT_TRUE(opened) << opened.error();
	for (const auto& [id, mesh] : meshes)
	{
		const auto& back = *std::get<MeshPtr>(opened->objects.Find(id)->shape);
		auto expected = *mesh;
		if (id == closed)
			hammermesh::RebuildEdges(expected);
		EXPECT_EQ(ends(back), ends(expected));
		// each corner still has the edge it starts
		for (std::uint32_t f = 0; f < back.FaceCount(); ++f)
		{
			const auto first = back.FaceStart(f), size = back.FaceSize(f);
			for (std::uint32_t k = 0; k < size; ++k)
			{
				const auto a = back.cornerVerts[first + k], b = back.cornerVerts[first + (k + 1) % size];
				const auto& edge = back.edges[back.cornerEdges[first + k]];
				ASSERT_EQ(std::pair(edge.a, edge.b), std::pair(std::min(a, b), std::max(a, b)));
			}
		}
	}
	// the same bytes when it's saved again
	const auto again = folder / "again";
	fs::create_directories(again);
	MapFile second(again / "town.gmxmap");
	ASSERT_TRUE(second.Save(opened->objects, {}));
	for (const auto& [name, bytes] : files)
	{
		if (name.starts_with("town/objects/"))
		{
			EXPECT_EQ(ReadFile(again / name), bytes) << name;
		}
	}
}

TEST_F(EditorMapFile, OnlyLooseEdgesAreWritten)
{
	std::mt19937 random(6);
	Object object;
	object.id = Id::New();
	auto mesh = Sheet(4, random);
	hammermesh::RebuildEdges(mesh);
	object.shape = std::make_shared<const hammermesh::MeshData>(mesh);
	Table table;
	table.Put(std::make_shared<const Object>(object));
	MapFile file(path);
	ASSERT_TRUE(file.Save(table, {}));
	const auto has = [&] { return std::ranges::any_of(Files(), [](const auto& each) { return each.second.find("\tedges ") != std::string::npos; }); };
	EXPECT_FALSE(has());
	mesh.edges.push_back({0, 15});
	object.shape = std::make_shared<const hammermesh::MeshData>(mesh);
	table.Put(std::make_shared<const Object>(object));
	ASSERT_TRUE(file.Save(table, {}));
	EXPECT_TRUE(has());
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
	auto file = std::make_unique<MapFile>(path);
	ASSERT_TRUE(file->Save(document.Objects(), {}));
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
	ASSERT_TRUE(file->Save(document.Objects(), {{}, {{"a", "b"}}, {}}));
	file.reset();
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
		// read as it is, and finished by an editor
		ExpectSame(document.Objects(), Open(path).objects);
		EXPECT_TRUE(fs::exists(folder / "town" / "saving"));
		auto opened = Open(path, MapFile::For::Editing);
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
	ASSERT_TRUE(MapFile(path).Save(document.Objects(), {}));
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
	ASSERT_TRUE(MapFile(path).Save(document.Objects(), {{}, {{"a", "b"}}, {}}));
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

namespace
{
	Object BigBox(std::string name, std::mt19937& random)
	{
		auto box = Box(std::move(name));
		box.shape = std::make_shared<const hammermesh::MeshData>(Sheet(150, random));
		return box;
	}
}

TEST_F(EditorMapFile, WhatComesBackAfterASaveWithoutItIsWhole)
{
	std::mt19937 random(7);
	Document document;
	auto big = BigBox("big", random);
	document.Do("Add", [&](auto& draft) { draft.Put(big), draft.Put(Box("small")); });
	MapFile file(path);
	ASSERT_TRUE(file.Save(document.Objects(), {}));
	const auto before = Files();
	document.Do("Delete", [&](auto& draft) { draft.Remove(big.id); });
	ASSERT_TRUE(file.Save(document.Objects(), {}));
	EXPECT_LT(Files().size(), before.size());
	document.Undo();
	ASSERT_TRUE(file.Save(document.Objects(), {}));
	EXPECT_TRUE(Files() == before);
	ExpectSame(document.Objects(), Open(path).objects);
}

TEST_F(EditorMapFile, NothingToWriteAfterAnUndo)
{
	Document document;
	std::vector<Id> ids;
	document.Do("Add", [&](auto& draft) {
		for (int i = 0; i < 3000; ++i)
		{
			auto box = Box("box");
			ids.push_back(box.id);
			draft.Put(std::move(box));
		}
	});
	MapFile file(path);
	ASSERT_TRUE(file.Save(document.Objects(), {}));
	document.Do("Delete", [&](auto& draft) {
		for (auto id : ids)
			draft.Remove(id);
	});
	document.Undo();
	EXPECT_EQ(file.Save(document.Objects(), {})->files, 0u);
}

TEST_F(EditorMapFile, OverABiggerMapOnlyTheNewOneIsLeft)
{
	std::mt19937 random(8);
	auto fill = [&](Document& document, int count) {
		document.Do("Add", [&](auto& draft) {
			draft.Put(BigBox("big", random));
			for (int i = 0; i < count; ++i)
				draft.Put(Box("box"));
		});
	};
	Document bigger, smaller;
	fill(bigger, 3000);
	fill(smaller, 10);
	{
		MapFile file(path);
		ASSERT_TRUE(file.Save(bigger.Objects(), {}));
		bigger.Watch([&](const Edit& edit) { EXPECT_TRUE(file.Record(edit)); });
		fill(bigger, 1);
	}
	// what's not the map's stays
	WriteFile(folder / "town" / "notes.txt", "mine");
	WriteFile(folder / "town" / "objects" / "notes.txt", "mine");
	ASSERT_TRUE(MapFile(path).Save(smaller.Objects(), {}));
	auto files = Files();
	EXPECT_EQ(files.erase("town/notes.txt"), 1u);
	EXPECT_EQ(files.erase("town/objects/notes.txt"), 1u);
	ASSERT_TRUE(MapFile(folder / "other.gmxmap").Save(smaller.Objects(), {}));
	std::size_t others = 0;
	for (const auto& [name, bytes] : Files())
		others += name.starts_with("other");
	EXPECT_EQ(files.size(), others);
	auto opened = Open(path);
	EXPECT_TRUE(opened.unsaved.empty());
	ExpectSame(smaller.Objects(), opened.objects);
}

TEST_F(EditorMapFile, MissingFilesAreAnError)
{
	for (int count : {0, 1, 2000})
	{
		Document document;
		document.Do("Add", [&](auto& draft) {
			for (int i = 0; i < count; ++i)
				draft.Put(Box("box"));
		});
		ASSERT_TRUE(MapFile(path).Save(document.Objects(), {}));
		ExpectSame(document.Objects(), Open(path).objects);
		std::vector<fs::path> files{path, folder / "town", folder / "town" / "objects"};
		for (auto& entry : fs::directory_iterator(folder / "town" / "objects"))
			files.push_back(entry.path());
		for (const auto& file : files)
		{
			fs::rename(file, folder / "away");
			for (auto what : {MapFile::For::Reading, MapFile::For::Editing})
			{
				auto opened = MapFile::Open(path, what);
				ASSERT_FALSE(opened) << file;
				EXPECT_TRUE(opened.error().starts_with("town")) << opened.error();
				EXPECT_NE(opened.error().find(" is missing"), std::string::npos) << opened.error();
			}
			fs::remove_all(file);
			fs::rename(folder / "away", file);
		}
		ExpectSame(document.Objects(), Open(path).objects);
	}
}

TEST_F(EditorMapFile, OneEditorAtATime)
{
	Document document;
	document.Do("Add", [&](auto& draft) { draft.Put(Box("a")); });
	ASSERT_TRUE(MapFile(path).Save(document.Objects(), {}));
	{
		auto one = Open(path, MapFile::For::Editing);
		auto two = MapFile::Open(path, MapFile::For::Editing);
		ASSERT_FALSE(two);
		EXPECT_EQ(two.error(), "town.gmxmap is open in another editor");
		EXPECT_FALSE(MapFile(path).Save(document.Objects(), {}));
		// a compile
		ExpectSame(document.Objects(), Open(path).objects);
		EXPECT_TRUE(one.file->Save(document.Objects(), {}));
	}
	Open(path, MapFile::For::Editing);
	EXPECT_FALSE(fs::exists(folder / "town" / "lock"));
}

TEST_F(EditorMapFile, WhatOthersDoToTheFiles)
{
	std::mt19937 random(9);
	Document document;
	document.Do("Add", [&](auto& draft) {
		draft.Put(BigBox("big", random));
		for (int i = 0; i < 2000; ++i)
			draft.Put(Box("box"));
	});
	MapFile file(path);
	ASSERT_TRUE(file.Save(document.Objects(), {}));
	const auto files = Files();
	// anything gone is written again
	std::vector<std::string> names;
	for (const auto& [name, bytes] : files)
	{
		if (name != "town/lock")
			names.push_back(name);
	}
	for (const auto& name : names)
	{
		fs::remove(folder / name);
		ASSERT_TRUE(file.Save(document.Objects(), {}));
		EXPECT_TRUE(Files() == files) << name;
	}
	for (const auto& name : names)
		fs::remove(folder / name);
	ASSERT_TRUE(file.Save(document.Objects(), {}));
	EXPECT_TRUE(Files() == files);

	// a checkout and back
	const auto objects = folder / "town" / "objects" / "3.txt";
	const auto text = ReadFile(objects);
	fs::last_write_time(objects, fs::file_time_type::clock::now() + std::chrono::hours(1));
	EXPECT_EQ(file.Save(document.Objects(), {})->files, 0u);
	EXPECT_FALSE(file.ChangedOutside());
	// someone's work
	for (const auto& changed : {objects, path})
	{
		const auto was = ReadFile(changed);
		WriteFile(changed, changed == path ? was + "\tkey value\n" : was.substr(was.find("\nobject") + 1));
		const auto theirs = ReadFile(changed);
		auto saved = file.Save(document.Objects(), {});
		ASSERT_FALSE(saved);
		EXPECT_TRUE(file.ChangedOutside());
		EXPECT_EQ(ReadFile(changed), theirs);
		ASSERT_TRUE(file.Save(document.Objects(), {}, true));
		EXPECT_FALSE(file.ChangedOutside());
		EXPECT_TRUE(Files() == files);
	}
}

// Every change to a file going wrong, once or from then on as in a crash. What's opened after is the old map or the new
// one, and a save that didn't say it failed is the new one
TEST_F(EditorMapFile, EveryWriteThatCanFail)
{
	std::mt19937 random(10);
	Document document;
	std::vector<Id> ids;
	document.Do("Add", [&](auto& draft) {
		draft.Put(BigBox("big", random));
		for (int i = 0; i < 1000; ++i)
		{
			auto box = Box("old");
			ids.push_back(box.id);
			draft.Put(std::move(box));
		}
	});
	const auto old = document.Objects();
	document.Do("Change", [&](auto& draft) {
		draft.Put(BigBox("another", random));
		// to another number of files, and some that stay
		for (std::size_t i = 0; i < 600; ++i)
			draft.Remove(ids[i]);
	});
	const auto now = document.Objects();
	auto isNow = [&](const Table& objects) { return objects.Size() == now.Size(); };
	int oldOnes = 0, newOnes = 0;
	for (const bool crash : {true, false})
	{
		for (const bool over : {false, true})
		{
			bool reached = true;
			for (int at = 0; reached; ++at)
			{
				fs::remove_all(folder / "town");
				fs::remove(path);
				auto file = std::make_unique<MapFile>(path);
				ASSERT_TRUE(file->Save(old, {{}, {{"a", "old"}}, {}}));
				Edit edit{"Edit", {{nullptr, std::make_shared<const Object>(Box("recorded"))}}};
				ASSERT_TRUE(file->Record(edit));
				// as Save As over it does
				if (over)
					file = nullptr, file = std::make_unique<MapFile>(path);
				std::atomic<int> count = 0;
				beforeFileChange = [&](const fs::path& changed) {
					const int i = count++;
					if (i == at || (crash && i > at))
					{
						// half of it
						if (changed.extension() == ".new" && i == at)
							std::ofstream(changed, std::ios::binary) << "obj";
						throw FileProblem(changed, "can't be written");
					}
				};
				auto saved = file->Save(now, {{}, {{"a", "new"}}, {}});
				beforeFileChange = nullptr;
				reached = count > at;
				const bool unfinished = file->Unfinished();
				if (!crash)
				{
					// it goes on, and what's done next isn't lost
					if (file->Lock())
						EXPECT_TRUE(file->Record(edit));
					if (!saved && !over)
						ExpectSame(unfinished ? now : old, Open(path).objects);
				}
				file.reset();
				for (auto what : {MapFile::For::Reading, MapFile::For::Editing})
				{
					auto opened = Open(path, what);
					const bool isNew = isNow(opened.objects);
					ExpectSame(isNew ? now : old, opened.objects);
					EXPECT_EQ(opened.settings.values[0].second, isNew ? "new" : "old");
					EXPECT_TRUE(opened.warnings.empty());
					if (saved)
						EXPECT_TRUE(isNew);
					// the edit before the save is in the new one only as a part of it
					EXPECT_EQ(opened.unsaved.size(), isNew ? (crash || !(saved || unfinished) ? 0u : 1u) : crash || over ? 1u : 2u);
					(isNew ? newOnes : oldOnes)++;
				}
				ASSERT_TRUE(Open(path, MapFile::For::Editing).file->Save(now, {}));
				ExpectSame(now, Open(path).objects);
			}
		}
	}
	EXPECT_GT(oldOnes, 50);
	EXPECT_GT(newOnes, 50);
}

TEST_F(EditorMapFile, AutosaveGoesOnAfterOneThatFailed)
{
	std::mt19937 random(11);
	Document document;
	document.Do("Add", [&](auto& draft) { draft.Put(Box("a")); });
	auto file = std::make_unique<MapFile>(path);
	ASSERT_TRUE(file->Save(document.Objects(), {}));
	std::vector<Edit> edits;
	document.Watch([&](const Edit& edit) { edits.push_back(edit); });
	auto expect = [&] {
		auto opened = Open(path);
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
		ExpectSame(document.Objects(), again.Objects());
	};
	for (int i = 0; i < 30; ++i)
	{
		document.Do("Add", [&](auto& draft) { draft.Put(i % 7 ? Box("b") : BigBox("big", random)); });
		if (i % 5 == 4)
			document.Undo();
		if (i % 3 == 1)
		{
			// the disk is full in the middle of it
			beforeFileChange = [&](const fs::path& changed) {
				if (changed.filename() == "autosave")
					std::ofstream(changed, std::ios::binary | std::ios::app) << "EDIT some of it";
				throw FileProblem(changed, "can't be written, the disk is full");
			};
		}
		bool right = true;
		for (const auto& edit : std::exchange(edits, {}))
			right = file->Record(edit) && right;
		EXPECT_EQ(right, i % 3 != 1);
		EXPECT_EQ(file->Behind(), !right);
		beforeFileChange = nullptr;
		if (i % 6 == 1)
			EXPECT_TRUE(file->CatchUp());
		if (!file->Behind())
			expect();
	}
	// cut short, it goes on from there
	const auto autosave = folder / "town" / "autosave";
	file.reset();
	const auto bytes = ReadFile(autosave);
	WriteFile(autosave, bytes.substr(0, bytes.size() - 5));
	auto opened = Open(path, MapFile::For::Editing);
	const auto have = opened.unsaved.size();
	ASSERT_GT(have, 0u);
	EXPECT_TRUE(opened.warnings.empty());
	EXPECT_TRUE(opened.file->Record({"Add", {{nullptr, std::make_shared<const Object>(Box("last"))}}}));
	opened = Open(path);
	ASSERT_FALSE(opened.unsaved.empty());
	EXPECT_TRUE(std::ranges::any_of(opened.unsaved.back().put, [](const Object& object) { return object.name == "last"; }));
}

TEST_F(EditorMapFile, AutosaveStaysSmall)
{
	std::mt19937 random(12);
	Document document;
	MapFile file(path);
	ASSERT_TRUE(file.Save({}, {}));
	document.Watch([&](const Edit& edit) { ASSERT_TRUE(file.Record(edit)); });
	auto box = Box("box");
	std::uintmax_t most = 0;
	for (int i = 0; i < 400; ++i)
	{
		hammermesh::MeshData mesh;
		for (int v = 0; v < 10000; ++v)
			mesh.positions.push_back({double(random()) / 3.0, double(random()) / 3.0, double(random()) / 3.0});
		box.shape = std::make_shared<const hammermesh::MeshData>(std::move(mesh));
		document.Do("Sculpt", [&](auto& draft) { draft.Put(box); });
		most = std::max(most, fs::file_size(folder / "town" / "autosave"));
	}
	EXPECT_GT(most, 60u << 20);
	EXPECT_LT(most, 70u << 20);
	auto opened = Open(path);
	EXPECT_TRUE(Same(opened.unsaved.back().put.back(), *document.Objects().Find(box.id)));
}

// One of all of a big map goes in as pieces, all of them or none
TEST_F(EditorMapFile, AnEditInPieces)
{
	Document document;
	auto file = std::make_unique<MapFile>(path);
	ASSERT_TRUE(file->Save({}, {}));
	document.Watch([&](const Edit& edit) { ASSERT_TRUE(file->Record(edit)); });
	document.Do("First", [&](auto& draft) { draft.Put(Box("a")); });
	document.Do("Add", [&](auto& draft) {
		for (int i = 0; i < 100000; ++i)
			draft.Put(Box("box"));
	});
	file.reset();
	auto opened = Open(path);
	ASSERT_EQ(opened.unsaved.size(), 2u);
	EXPECT_EQ(opened.unsaved[1].put.size(), 100000u);
	const auto autosave = folder / "town" / "autosave";
	const auto bytes = ReadFile(autosave);
	WriteFile(autosave, bytes.substr(0, bytes.size() / 2));
	opened = Open(path, MapFile::For::Editing);
	EXPECT_EQ(opened.unsaved.size(), 1u);
	ASSERT_TRUE(opened.file->Record({"Last", {{nullptr, std::make_shared<const Object>(Box("last"))}}}));
	opened = Open(path);
	ASSERT_EQ(opened.unsaved.size(), 1u);
	EXPECT_EQ(opened.unsaved[0].put.size(), 2u);
}

TEST_F(EditorMapFile, ReadWhileItsSaved)
{
	Document document;
	auto edit = [&](int round) {
		document.Do("Edit", [&](auto& draft) {
			// all of one round, over another number of files each time
			for (const auto& name : {"a", "b"})
			{
				for (int i = 0; i < 300 + round % 3 * 500; ++i)
				{
					auto box = Box(name);
					box.placement.origin.x = round;
					draft.Put(std::move(box));
				}
			}
			document.Objects().ForEach([&](const ObjectPtr& object) { draft.Remove(object->id); });
		});
	};
	edit(0);
	MapFile file(path);
	ASSERT_TRUE(file.Save(document.Objects(), {}));
	std::atomic<bool> stop = false;
	std::atomic<int> reads = 0;
	std::jthread reader([&] {
		while (!stop)
		{
			auto opened = MapFile::Open(path);
			ASSERT_TRUE(opened) << opened.error();
			std::map<double, int> rounds;
			opened->objects.ForEach([&](const ObjectPtr& object) { ++rounds[object->placement.origin.x]; });
			ASSERT_EQ(rounds.size(), 1u);
			ASSERT_EQ(opened->objects.Size(), static_cast<std::size_t>(600 + static_cast<int>(rounds.begin()->first) % 3 * 1000));
			++reads;
		}
	});
	for (int round = 1; round < 60 || reads < 10; ++round)
	{
		edit(round);
		auto saved = file.Save(document.Objects(), {});
		ASSERT_TRUE(saved) << saved.error();
		std::this_thread::sleep_for(std::chrono::milliseconds(20));
	}
	stop = true;
}

TEST_F(EditorMapFile, LongPaths)
{
	std::mt19937 random(13);
	Document document;
	document.Do("Add", [&](auto& draft) { draft.Put(BigBox("big", random)); });
	auto deep = folder;
	for (int i = 0; i < 6; ++i)
		deep /= std::string(60, static_cast<char>('a' + i));
	fs::create_directories(LongPath(deep));
	const auto map = deep / "town.gmxmap";
	{
		MapFile file(map);
		auto saved = file.Save(document.Objects(), {});
		ASSERT_TRUE(saved) << saved.error();
		EXPECT_TRUE(file.Record({"Add", {{nullptr, std::make_shared<const Object>(Box("a"))}}}));
	}
	auto opened = Open(map, MapFile::For::Editing);
	ExpectSame(document.Objects(), opened.objects);
	EXPECT_EQ(opened.unsaved.size(), 1u);
	const auto missing = MapFile::Open(deep / "city.gmxmap");
	ASSERT_FALSE(missing);
	EXPECT_EQ(missing.error(), "city.gmxmap is missing");
	opened.file.reset();
	// from the inside out, what's too deep first
	for (auto inside = deep; inside != folder; inside = inside.parent_path())
		fs::remove_all(LongPath(inside));
}

TEST_F(EditorMapFile, ViewsStayOutOfGit)
{
	EXPECT_EQ(MapFile::ReadViews(path), "");
	MapFile::WriteViews(path, "not without a map\n");
	EXPECT_FALSE(fs::exists(folder / "town"));
	ASSERT_TRUE(MapFile(path).Save({}, {}));
	// saved before there were any
	WriteFile(folder / "town" / ".gitignore", "autosave*\n*.new\nsaving\nlock\n");
	MapFile::WriteViews(path, "1 2 3\n");
	EXPECT_EQ(MapFile::ReadViews(path), "1 2 3\n");
	EXPECT_NE(ReadFile(folder / "town" / ".gitignore").find("\nviews\n"), std::string::npos);
	// somebody's own is left alone
	WriteFile(folder / "town" / ".gitignore", "mine\n");
	MapFile::WriteViews(path, "4\n");
	EXPECT_EQ(ReadFile(folder / "town" / ".gitignore"), "mine\n");
	EXPECT_TRUE(MapFile::Open(path));
}

TEST_F(EditorMapFile, WhatErrorsSay)
{
	auto error = [&](std::string_view text) {
		WriteFile(path, text);
		return MapFile::Open(path).error();
	};
	fs::create_directories(folder / "town" / "objects");
	EXPECT_EQ(error(""), "town.gmxmap isn't a GMX map");
	EXPECT_EQ(error("versioninfo\n{\n"), "town.gmxmap isn't a GMX map");
	EXPECT_EQ(error("gmxmap 2\n"), "town.gmxmap is from a newer GMX");
	EXPECT_EQ(error("gmxmap 1\nfiles 1\nsettings\n"), "town/objects/0.txt is missing");
	WriteFile(folder / "town" / "objects" / "0.txt", "object 1\n");
	EXPECT_EQ(MapFile::Open(path).error(), "town.gmxmap, objects/0.txt, line 1: not an id");
	EXPECT_EQ(MapFile(folder / "town.txt").Save({}, {}).error(), "town.txt isn't a .gmxmap");
}
