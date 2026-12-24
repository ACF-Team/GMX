#include "editor_qt/logic/sample.h"

#include "editor_qt/logic/numbers.h"

#include <cmath>

namespace gmx::editor
{
	using math::Vector3d;

	MeshPtr BoxMesh(const Vector3d& min, const Vector3d& max, std::vector<std::string> materials)
	{
		hammermesh::MeshData mesh;
		mesh.materials = std::move(materials);
		for (std::uint32_t i = 0; i < 8; ++i)
			mesh.positions.push_back({i & 1 ? max.x : min.x, i & 2 ? max.y : min.y, i & 4 ? max.z : min.z});
		// clockwise from outside
		constexpr std::uint32_t faces[6][4] = {{0, 4, 5, 1}, {3, 7, 6, 2}, {2, 6, 4, 0}, {1, 5, 7, 3}, {4, 6, 7, 5}, {0, 1, 3, 2}};
		std::vector<hammermesh::EdgeVerts> edges;
		for (const auto& face : faces)
		{
			mesh.faceFirst.push_back(static_cast<std::uint32_t>(mesh.cornerVerts.size()));
			mesh.faceSize.push_back(4);
			for (int i = 0; i < 4; ++i)
			{
				const auto a = std::min(face[i], face[(i + 1) % 4]), b = std::max(face[i], face[(i + 1) % 4]);
				std::uint32_t edge = 0;
				while (edge < edges.size() && (edges[edge].a != a || edges[edge].b != b))
					++edge;
				if (edge == edges.size())
					edges.push_back({a, b});
				mesh.cornerVerts.push_back(face[i]);
				mesh.cornerEdges.push_back(edge);
			}
		}
		mesh.edges.assign(edges);
		for (std::uint32_t face = 0; face < 6; ++face)
		{
			hammermesh::FaceMapping mapping{hammermesh::BrushMapping, {1, 0, 0, 0}, {0, 0, -1, 0}, {0.25f, 0.25f}, 0};
			if (face == 2 || face == 3)
				mapping.uAxis[0] = 0, mapping.uAxis[1] = 1;
			if (face >= 4)
				mapping.vAxis[1] = -1, mapping.vAxis[2] = 0;
			mesh.SetMapping(face, mapping);
		}
		return std::make_shared<const hammermesh::MeshData>(std::move(mesh));
	}

	namespace
	{
		class Maker
		{
		public:
			explicit Maker(Table& table) : table_(table) {}

			Id Folder(std::string name, Id in = {})
			{
				Object object;
				object.name = std::move(name);
				object.folder = in;
				return Put(std::move(object));
			}

			Id Box(Id folder, std::string name, Vector3d min, Vector3d max, std::vector<std::string> materials, std::shared_ptr<const Entity> entity = nullptr)
			{
				Object object;
				object.name = std::move(name);
				object.folder = folder;
				object.placement.origin = (min + max) * 0.5;
				const auto half = (max - min) * 0.5;
				object.shape = BoxMesh(-half, half, std::move(materials));
				object.entity = std::move(entity);
				return Put(std::move(object));
			}

			Id Point(Id folder, std::string name, Vector3d at, Entity entity)
			{
				Object object;
				object.name = std::move(name);
				object.folder = folder;
				object.placement.origin = at;
				object.entity = std::make_shared<const Entity>(std::move(entity));
				return Put(std::move(object));
			}

			Id Put(Object object)
			{
				// the same ones each time
				seed_ += 0x9e3779b97f4a7c15u;
				auto x = seed_;
				x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9u;
				x = (x ^ (x >> 27)) * 0x94d049bb133111ebu;
				object.id = {x ^ (x >> 31)};
				const auto id = object.id;
				table_.Put(std::make_shared<const Object>(std::move(object)));
				return id;
			}

		private:
			Table& table_;
			std::uint64_t seed_ = 0;
		};
	}

	std::unique_ptr<Document> SampleMap(std::size_t crates)
	{
		Table table;
		Maker make(table);
		const auto street = make.Folder("Street");
		make.Box(street, "Road", {-1024, -768, -8}, {1536, -384, 0}, {"concrete/concretefloor001a"});
		make.Box(street, "Sidewalk", {-1024, -384, 0}, {1536, -64, 8}, {"concrete/concretefloor023a"});
		make.Point(street, "info_player_start", {-420, -420, 8}, {"info_player_start", {}, {}});
		make.Point(street, "light_environment", {-500, 0, 700}, {"light_environment", {{"_light", "255 244 214 400"}, {"pitch", "-45"}}, {}});

		const auto warehouse = make.Folder("Warehouse");
		make.Box(warehouse, "Walls", {-304, -64, 0}, {336, 320, 256}, {"brick/brickwall017a", "plaster/plasterwall034a"});
		make.Box(warehouse, "Roll-up door", {-224, -68, 52}, {-64, -62, 136}, {"metal/metaldoor061a"},
			std::make_shared<const Entity>(Entity{"func_door",
				{{"targetname", "warehouse_door"}, {"speed", "100"}, {"movedir", "-90 0 0"}, {"lip", "8"}, {"wait", "4"}, {"noise1", "doors/door_metal_large_open1.wav"},
					{"rendercolor", "255 255 255"}, {"spawnflags", "32"}},
				{{"OnFullyOpen", "awning_light", "TurnOn", "", 0.0, -1}, {"OnFullyClosed", "awning_light", "TurnOff", "", 0.0, -1}}}));
		make.Box(warehouse, "Door trigger", {40, -360, 8}, {180, -220, 128}, {"tools/toolstrigger"},
			std::make_shared<const Entity>(Entity{"trigger_multiple", {{"wait", "1"}}, {{"OnStartTouch", "warehouse_door", "Open", "", 0.0, -1}}}));
		make.Point(warehouse, "Awning light", {-90, -90, 196}, {"light", {{"targetname", "awning_light"}, {"_light", "255 255 255 200"}}, {}});
		make.Point(warehouse, "Door relay", {-240, -250, 40}, {"logic_relay", {{"targetname", "door_relay"}}, {}});
		make.Point(warehouse, "Street hum", {90, -300, 60}, {"ambient_generic", {{"message", "ambient/atmosphere/city_beacon_loop1.wav"}}, {}});

		const auto apartments = make.Folder("Apartments");
		for (int i = 0; i < 214; ++i)
		{
			const double x = 420.0 + (i % 18) * 56.0, z = 24.0 + (i / 18) * 64.0;
			make.Box(apartments, "Window " + std::to_string(i + 1), {x, 180, z}, {x + 36, 188, z + 48}, {"brick/brickwall045i"});
		}
		const auto blockout = make.Folder("Blockout");
		make.Box(blockout, "Steps", {260, -420, 0}, {460, -260, 48}, {"dev/dev_measuregeneric01"});
		make.Box(blockout, "Platform", {300, -340, 48}, {460, -260, 96}, {"dev/dev_measuregeneric01"});

		if (crates > 0)
		{
			const auto all = make.Folder("Crates");
			const auto mesh = BoxMesh({-16, -16, 0}, {16, 16, 32}, {"wood/woodwall030a"});
			const auto side = static_cast<std::size_t>(std::ceil(std::sqrt(static_cast<double>(crates))));
			constexpr std::size_t each = 1000;
			Id folder = all;
			for (std::size_t i = 0; i < crates; ++i)
			{
				// half of them in folders, half in one big one
				if (i < crates / 2 && i % each == 0)
					folder = make.Folder("Yard " + std::to_string(i / each + 1), all);
				else if (i == crates / 2)
					folder = all;
				Object object;
				object.name = "crate_" + std::to_string(i + 1);
				object.folder = folder;
				object.placement.origin = {(static_cast<double>(i % side) - static_cast<double>(side) * 0.5) * 48.0, 2000.0 + static_cast<double>(i / side) * 48.0, 0.0};
				object.shape = mesh;
				make.Put(std::move(object));
			}
		}
		return std::make_unique<Document>(std::move(table));
	}

	namespace
	{
		using Kind = Property::Kind;

		EntityInfo::Key Setting(const char* name, const char* text, Kind kind = Kind::Text, const char* fallback = "", const char* icon = "")
		{
			return {name, text, kind, fallback, {}, icon, *icon ? FgdType::Sound : FgdType::String};
		}

		/// Something to browse
		void MakeUpContent(Editor& editor)
		{
			const auto name = Setting("targetname", "Name");
			editor.entities.Add({"func_door",
				{name, Setting("speed", "Speed", Kind::Number, "100"), Setting("movedir", "Move Direction", Kind::Text, "0 0 0"), Setting("lip", "Lip", Kind::Number, "0"),
					Setting("wait", "Delay Before Reset", Kind::Number, "4"), Setting("noise1", "Start Sound", Kind::Text, "", "sound"), Setting("rendercolor", "Render Color", Kind::Color, "255 255 255")},
				{{1, "Starts Open", false}, {1024, "Touch Opens", false}, {32, "Toggle", false}}, {"Open", "Close", "Toggle", "Lock", "Unlock"},
				{"OnOpen", "OnClose", "OnFullyOpen", "OnFullyClosed"}, EntityInfo::Kind::Solid});
			editor.entities.Add({"trigger_multiple", {name, Setting("wait", "Delay Before Reset", Kind::Number, "1")}, {{1, "Clients", true}, {2, "NPCs", false}, {8, "Physics Objects", false}},
				{"Enable", "Disable"}, {"OnTrigger", "OnStartTouch", "OnEndTouch"}, EntityInfo::Kind::Solid});
			editor.entities.Add({"light", {name, Setting("_light", "Brightness", Kind::Text, "255 255 255 200"), Setting("style", "Appearance", Kind::Number, "0")}, {{1, "Initially dark", false}},
				{"TurnOn", "TurnOff", "Toggle"}, {}});
			editor.entities.Add({"light_environment", {Setting("pitch", "Pitch", Kind::Number, "0"), Setting("_light", "Brightness", Kind::Text, "255 255 255 200")}, {}, {}, {}});
			editor.entities.Add({"logic_relay", {name}, {{1, "Only trigger once", false}, {2, "Allow fast retrigger", false}}, {"Trigger", "Enable", "Disable"}, {"OnTrigger", "OnSpawn"}});
			editor.entities.Add({"ambient_generic", {name, Setting("message", "Sound Name", Kind::Text, "", "sound"), Setting("health", "Volume", Kind::Number, "10")}, {{1, "Play everywhere", false}},
				{"PlaySound", "StopSound"}, {}});
			editor.entities.Add({"info_player_start", {}, {}, {}, {}});

			editor.libraries[0].Set({"metal/metaldoor061a", "brick/brickwall017a", "brick/brickwall003a", "brick/brickwall031a", "concrete/concretefloor023a", "concrete/concretewall004a",
				"plaster/plasterwall034a", "metal/metalroof005a", "wood/woodwall030a", "brick/brickwall045i", "nature/grassfloor002a", "concrete/concretefloor001a", "tools/toolstrigger", "tools/toolsnodraw",
				"dev/dev_measuregeneric01", "concrete/concretefloor019a", "stone/stonewall025a", "wood/woodfloor006a", "metal/metaldoor028a", "concrete/concretewall071a", "plaster/plasterwall003a",
				"metal/metaldoor013a", "building_template/building_template002a", "tools/toolsclip", "tools/toolsskybox", "glass/glasswindow007a", "tile/tilefloor001a"});
			editor.libraries[1].Set({"props_c17/oildrum001.mdl", "props_junk/wood_crate001a.mdl", "props_junk/wood_crate002a.mdl", "props_wasteland/barricade001a.mdl"});
			std::vector<std::string> classes;
			for (const auto& [classname, info] : editor.entities.All())
				classes.push_back(classname);
			editor.libraries[2].Set(std::move(classes));
			editor.libraries[3].Set({"doors/door_metal_large_open1.wav", "ambient/atmosphere/city_beacon_loop1.wav"});

			editor.fgds = {{"garrysmod.fgd", "Garry's Mod", true}, {"gmx.fgd", "GMX", true}, {"my_addon.fgd", "my_addon", true}};
		}
	}

	void OpenSample(Editor& editor, std::size_t crates)
	{
		if (editor.entities.All().empty())
			MakeUpContent(editor);
		auto map = SampleMap(crates);
		Id door, warehouse;
		map->Objects().ForEach([&](const ObjectPtr& object) {
			if (object->name == "Roll-up door")
				door = object->id;
		});
		warehouse = map->Objects().Find(door)->folder;
		editor.Open(LoadedMap::From(std::move(map), "downtown_corner.gmxmap"));
		editor.Tree().SetOpen(warehouse, true);
		editor.Tree().Visit(0, 100, [&](std::size_t, const ObjectTree::Row& row) {
			if (row.object->name == "Street")
				editor.Tree().SetOpen(row.object->id, true);
		});
		editor.Select(door, false);
	}
}
