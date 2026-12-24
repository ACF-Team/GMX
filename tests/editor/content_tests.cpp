#include "game_fixtures.h"
#include "random_steps.h"

#include "editor/fgd.h"
#include "editor/files.h"
#include "editor/game_materials.h"
#include "editor/game_models.h"
#include "editor/ogg.h"
#include "editor_qt/logic/browse.h"
#include "editor_qt/logic/content.h"
#include "editor_qt/logic/make_paint.h"
#include "editor_qt/logic/operation.h"
#include "editor_qt/logic/pictures.h"
#include "editor_qt/logic/sample.h"
#include "editor_qt/logic/settings.h"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <map>
#include <random>

namespace gmx::editor
{
	namespace
	{
		namespace fs = std::filesystem;
		using fixtures::Folder;

		/// Takes what comes until it's all there
		void Settle(Content& content, Editor& editor, const Store& store)
		{
			const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(20);
			do
			{
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
				content.Take(editor, store);
			} while (content.Busy() && std::chrono::steady_clock::now() < end);
			content.Take(editor, store);
			while (content.Busy() && std::chrono::steady_clock::now() < end)
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
			content.Take(editor, store);
			ASSERT_FALSE(content.Busy());
		}

		constexpr const char* Things = R"(
// made up
@mapsize(-16384, 16384)
@BaseClass = Named [ targetname(target_source) : "Name" : : "What others call it" ]
@BaseClass base(Named) size(-4 -4 0, 4 4 8) color(10 20 30) = Lamp
[
	_light(color255) : "Brightness" : "255 255 255 200"
	style(Choices) : "Appearance" : 0 : "How it "+
		"flickers" =
	[
		0 : "Normal"
		"mm" : "Fast"
	]
	spawnflags(flags) = [ 1 : "Dark" : 0  4 : "Loud" : 1 ]
	input TurnOn(void) : "On"
	output OnBreak(ehandle)
]
@PointClass base(Lamp) iconsprite("Editor\Lamp.vmt") sphere(radius) halfgridsnap = lamp_big : "A big lamp"
[
	radius(float) readonly : "Radius" : 1.5
	count(integer) report : "Count"
	lit(boolean) : "Lit" : "Yes"
	spawnflags(flags) = [ 2 : "Tall" : 1 ]
	input TurnOn(bool)
	input SetRadius(float)
]
@SolidClass base(Named) studio("models/lamp.mdl") = func_lamp [ noise(*sound) : "Sound" ]
@AutoVisGroup = "Auto" [ "Lamps" [ "lamp_big" ] ]
@exclude lamp_small
@NPCClass base(Lamp) size(32 32 72) = npc_lamp []
)";
	}

	TEST(EditorFgd, ReadsClasses)
	{
		Fgd fgd;
		fgd.Read("things.fgd", Things);
		EXPECT_EQ(fgd.Classes().size(), 5u);
		EXPECT_EQ(fgd.Log(), std::vector<std::string>{"things.fgd 29: unknown section exclude"});

		const auto& lamp = *fgd.Find("lamp_big");
		EXPECT_EQ(lamp.kind, FgdClass::Kind::Point);
		EXPECT_EQ(lamp.description, "A big lamp");
		EXPECT_TRUE(lamp.halfGridSnap);
		EXPECT_EQ((*lamp.size)[1], (std::array{4.0, 4.0, 8.0}));
		EXPECT_EQ(*lamp.color, (std::array<std::uint8_t, 3>{10, 20, 30}));
		EXPECT_EQ(lamp.Helper("IconSprite")->parameters, std::vector<std::string>{"Editor\\Lamp.vmt"});
		std::vector<std::string> names;
		for (const auto& key : lamp.keys)
			names.push_back(key.name + "=" + key.fallback);
		EXPECT_EQ(names, (std::vector<std::string>{"targetname=", "_light=255 255 255 200", "style=0", "spawnflags=2", "radius=1.5", "count=0", "lit=1"}));
		EXPECT_EQ(lamp.keys[2].description, "How it flickers");
		EXPECT_EQ(lamp.keys[2].items[1].value, "mm");
		EXPECT_TRUE(lamp.keys[4].readOnly);
		EXPECT_TRUE(lamp.keys[5].report);
		ASSERT_EQ(lamp.keys[3].items.size(), 3u);
		EXPECT_EQ(lamp.keys[3].items[0].text, "Tall");
		EXPECT_EQ(lamp.keys[3].items[2].text, "Loud");
		// the first one of a name
		ASSERT_EQ(lamp.inputs.size(), 2u);
		EXPECT_EQ(lamp.inputs[0].type, "void");
		EXPECT_EQ(lamp.outputs[0].type, "target_destination");
		EXPECT_EQ((*fgd.Find("npc_lamp")->size)[0], (std::array{-16.0, -16.0, -36.0}));
		EXPECT_TRUE(fgd.Find("func_lamp")->keys[1].report);
	}

	TEST(EditorFgd, ABrokenClassLosesOnlyItself)
	{
		Fgd fgd;
		fgd.Read("a.fgd", "@PointClass = one [ a(string) : \"A\" ]\r\n"
						  "@PointClass = two [ a(string : \"A\" ]\r\n"
						  "@PointClass base(Nothing) = three [ a(string) : \"A\r\n b(what) : \"B\" : \"1\" ]\r\n"
						  "@PointClass = four [ key b(string) : \"B\" c(choices) : \"C\" ]\r\n"
						  "@PointClass = 5five [ ]\r\n"
						  "@PointClass = six [ a(string) : \"never ends ]");
		std::vector<std::string> names;
		for (const auto& each : fgd.Classes())
			names.push_back(each.name);
		EXPECT_EQ(names, (std::vector<std::string>{"one", "three", "four", "5five"}));
		EXPECT_EQ(fgd.Find("three")->keys[0].text, "A");
		EXPECT_EQ(fgd.Find("three")->keys[1].fallback, "1");
		EXPECT_GE(fgd.Log().size(), 5u);
	}

	TEST(EditorFgd, StringsGoOverLines)
	{
		Fgd fgd;
		fgd.Read("a.fgd", "@PointClass = one : \"two\nlines\"\n[ a(string) : \"A\" : \"b\\nc\\d\" ]\n");
		ASSERT_EQ(fgd.Classes().size(), 1u);
		EXPECT_EQ(fgd.Classes()[0].description, "two\nlines");
		EXPECT_EQ(fgd.Classes()[0].keys[0].fallback, "b\nc\\d");
	}

	TEST(EditorFgd, IncludesOnce)
	{
		const std::map<std::string, std::string, std::less<>> files{{"base.fgd", "@include \"main.fgd\"\n@BaseClass = Base [ a(string) : \"A\" ]"}};
		Fgd fgd;
		fgd.Read("main.fgd", "@include \"base.fgd\"\n@include \"gone.fgd\"\n@PointClass base(Base) = one []\n@PointClass = one [ b(string) ]", [&](std::string_view name) -> std::optional<std::string> {
			const auto found = files.find(name);
			return found != files.end() ? std::optional(found->second) : std::nullopt;
		});
		ASSERT_EQ(fgd.Classes().size(), 2u);
		// the last one of a name
		EXPECT_EQ(fgd.Find("one")->keys[0].name, "b");
		EXPECT_EQ(fgd.Log(), (std::vector<std::string>{"main.fgd 2: gone.fgd isn't there"}));
	}

	TEST(EditorFgd, TakesAnything)
	{
		// each class has all that's in the one before twice
		std::string doubling = "@BaseClass = a0 [ k(string) : \"" + std::string(100000, 'x') + "\" input I(void) ]\n";
		for (int i = 1; i < 20000; ++i)
			doubling += "@BaseClass base(a" + std::to_string(i - 1) + ", a" + std::to_string(i - 1) + ") = a" + std::to_string(i) + " []\n";
		Fgd().Read("big.fgd", doubling);

		std::mt19937 dice(1);
		const std::string from = Things;
		const auto end = std::chrono::steady_clock::now() + std::chrono::duration<double>(steps::NumberFrom("GMX_EDITOR_FUZZ_SECONDS", 1.0));
		constexpr std::string_view marks = "@[]():=+\"\n\r/\\-.,*#0aZ_ ";
		while (std::chrono::steady_clock::now() < end)
		{
			auto text = from;
			for (auto count = dice() % 8 + 1; count > 0; --count)
			{
				const std::size_t at = dice() % text.size(), many = dice() % 40;
				switch (dice() % 4)
				{
				case 0:
					text.erase(at, many);
					break;
				case 1:
					text.insert(at, 1, marks[dice() % marks.size()]);
					break;
				case 2:
					text[at] = static_cast<char>(dice());
					break;
				default:
					text.insert(at, from.substr(dice() % from.size(), many));
				}
				if (text.empty())
					text = "@";
			}
			Fgd fgd;
			fgd.Read("a.fgd", text, [&](std::string_view) { return text; });
			for (const auto& each : fgd.Classes())
				InfoOf(each);
		}
	}

	TEST(EditorContent, FindsFgds)
	{
		Folder game;
		game.Write("bin/garrysmod.fgd", "@include \"base.fgd\"\n@SolidClass base(Named) = func_wall []\n@SolidClass = thing_solid []");
		game.Write("bin/base.fgd", "@BaseClass = Named [ targetname(target_source) : \"Name\" ]");
		game.Write("garrysmod/addons/lamps/Lamps.FGD", "@include \"base.fgd\"\n@PointClass base(Named) = lamp [ model(studio) : \"Model\" noise(sound) : \"Sound\" pitch(integer) : \"Pitch\" : 100 ]");
		game.Write("garrysmod/addons/other/bin/broken.fgd", "nothing");
		Editor editor;
		Store store;
		store.Set("fgd.other/bin/broken.fgd", "0");
		Content content({game.path, "@PointClass = gmx_map []", game.path / "kept"}, [] {});
		content.Find();
		Settle(content, editor, store);
		std::vector<std::string> files;
		for (const auto& fgd : editor.fgds)
			files.push_back(fgd.file + (fgd.on ? " " : " off ") + fgd.from);
		EXPECT_EQ(files, (std::vector<std::string>{"garrysmod.fgd Garry's Mod", "gmx.fgd GMX", "lamps/Lamps.FGD lamps", "other/bin/broken.fgd off other"}));
		EXPECT_EQ(*editor.libraries[2].items, (std::vector<std::string>{"func_wall", "gmx_map", "lamp", "thing_solid"}));
		const auto& lamp = *editor.entities.Find("lamp");
		EXPECT_EQ(lamp.keys[1].icon, "box");
		EXPECT_EQ(lamp.keys[2].icon, "sound");
		EXPECT_EQ(lamp.keys[3].kind, Property::Kind::Number);
		EXPECT_TRUE(editor.entities.IsSolid("thing_solid"));
		EXPECT_FALSE(editor.entities.IsSolid("lamp"));
		EXPECT_TRUE(editor.entities.IsSolid("trigger_none_has"));

		SetFgd(editor, store, 2, false);
		content.ReadFgds(editor.fgds);
		Settle(content, editor, store);
		EXPECT_EQ(editor.entities.Find("lamp"), nullptr);
		EXPECT_NE(editor.entities.Find("gmx_map"), nullptr);
	}

	TEST(EditorContent, ClassesToChooseFrom)
	{
		Editor editor;
		OpenSample(editor);
		const auto names = [&](std::optional<bool> solid, std::string_view now) {
			std::vector<std::string> all;
			for (const auto& each : editor.entities.Classes(solid, now))
				all.push_back(each.value);
			return all;
		};
		EXPECT_EQ(names(true, "func_door"), (std::vector<std::string>{"func_door", "trigger_multiple"}));
		EXPECT_EQ(names(true, "my_thing"), (std::vector<std::string>{"my_thing", "func_door", "trigger_multiple"}));
		EXPECT_EQ(names(true, "light"), (std::vector<std::string>{"func_door", "light", "trigger_multiple"}));
		EXPECT_EQ(names({}, "").size(), editor.entities.All().size());
	}

	namespace
	{
		std::vector<std::string> NamesIn(const GameFiles& files)
		{
			std::vector<std::string> names;
			for (std::size_t i = 0; i < files.Count(); ++i)
				names.emplace_back(files.Name(i));
			return names;
		}

		std::string TextIn(const GameFiles& files, std::string_view name, std::size_t most = SIZE_MAX)
		{
			const auto bytes = files.Read(name, most);
			return bytes ? std::string(bytes->begin(), bytes->end()) : "none";
		}

		/// A game with something in each kind of place
		void MakeGame(const Folder& all)
		{
			const auto [list, part] = fixtures::Vpk({{"materials/brick/wall.vmt", "LightmappedGeneric { $basetexture Brick\\wall }"}, {"materials/brick/wall.vtf", fixtures::Vtf(64, 32, 0xff102030)},
														{"sound/door/open.wav", "RIFF"}, {"readme.txt", "x"}},
				10);
			all.Write("game/garrysmod/garrysmod_dir.vpk", list);
			all.Write("game/garrysmod/garrysmod_000.vpk", part);
			all.Write("game/garrysmod/Materials/Own/Door.VMT", "UnlitGeneric { $basetexture own/door $translucent 1 }");
			all.Write("game/garrysmod/materials/own/door.vtf", fixtures::Vtf(256, 256, 0x80ff0000, 9));
			all.Write("game/garrysmod/lua/a.lua", "x");
			all.Write("game/garrysmod/addons/lamps/materials/lamp.vmt", "patch { include materials/brick/wall.vmt insert { $surfaceprop metal } }");
			all.Write("game/garrysmod/addons/lamps/materials/brick/wall.vmt", "another");
			all.Write("workshop/content/4000/12/a.gma", fixtures::Gma("Twelve", {{"models/twelve.mdl", "IDST"}, {"materials/gone.vmt", "UnlitGeneric { $basetexture nothing }"}}));
			all.Write("workshop/content/4000/13/b.gma", fixtures::Gma("Thirteen", {{"models/thirteen.mdl", "IDST"}}));
			all.Write("game/garrysmod/cfg/addonnomount.txt", "\"addonnomount\" { \"1\" \"13\" }");
			all.Write("other/cstrike/models/chair.mdl", "IDST");
			all.Write("other/cstrike/scripts/game_sounds_doors.txt", "\"Doors.Open\" { channel CHAN_AUTO wave \")Door\\Open.wav\" } // more\n Doors.Any { rndwave { wave a.wav wave b.wav } } Doors.None { volume 1 }");
			all.Write("other/cstrike/scripts/soundscapes_x.txt", "x { playrandom { rndwave { wave a.wav } } }");
			all.Write("game/garrysmod/cfg/mount.cfg", "\"mountcfg\" { \"cstrike\" \"" + SlashedOf(all.path) + "/other/cstrike\" // \"tf\" \"x\"\n }");
		}
	}

	TEST(EditorContent, GameFilesFromEverywhere)
	{
		Folder all;
		MakeGame(all);
		// as deep as Steam has it
		const auto places = PlacesOf(all.path / "game");
		std::vector<std::string> addons;
		for (const auto& place : places)
		{
			if (!place.addon.empty())
				addons.push_back(place.addon);
		}
		EXPECT_EQ(addons, std::vector<std::string>{"lamps"});
		auto more = places;
		more.push_back({all.path / "workshop/content/4000/12/a.gma", GamePlace::Kind::Gma});
		const auto files = GameFiles::Find(more);
		ASSERT_TRUE(files);
		EXPECT_EQ(NamesIn(*files), (std::vector<std::string>{"materials/brick/wall.vmt", "materials/brick/wall.vtf", "materials/gone.vmt", "materials/lamp.vmt", "materials/own/door.vmt",
									   "materials/own/door.vtf", "models/chair.mdl", "models/twelve.mdl", "scripts/game_sounds_doors.txt", "scripts/soundscapes_x.txt", "sound/door/open.wav"}));
		// the game's comes before the addon's, and starts in the list itself
		EXPECT_EQ(TextIn(*files, "materials/brick/wall.vmt"), "LightmappedGeneric { $basetexture Brick\\wall }");
		EXPECT_EQ(TextIn(*files, "materials/brick/wall.vmt", 12), "LightmappedG");
		EXPECT_EQ(TextIn(*files, "materials/brick/wall.vmt", 4), "Ligh");
		EXPECT_EQ(TextIn(*files, "materials/gone.vmt"), "UnlitGeneric { $basetexture nothing }");
		EXPECT_EQ(TextIn(*files, "materials/own/door.vmt"), "UnlitGeneric { $basetexture own/door $translucent 1 }");
		EXPECT_EQ(TextIn(*files, "models/none.mdl"), "none");
		EXPECT_EQ(files->PlaceOf(*files->Find("models/twelve.mdl")).addon, "Twelve");
		EXPECT_EQ(files->Under("materials/brick/"), (std::pair<std::size_t, std::size_t>(0, 2)));

		// kept, and only what changed is another
		const auto kept = all.path / "kept/files";
		ASSERT_TRUE(files->Save(kept));
		const auto loaded = GameFiles::Load(kept);
		ASSERT_TRUE(loaded);
		EXPECT_EQ(NamesIn(*loaded), NamesIn(*files));
		EXPECT_TRUE(GameFiles::Find(more, loaded.get())->Same(*loaded));
		all.Write("game/garrysmod/addons/lamps/materials/new.vmt", "UnlitGeneric {}");
		const auto now = GameFiles::Find(more, loaded.get());
		EXPECT_FALSE(now->Same(*loaded));
		EXPECT_TRUE(now->Find("materials/new.vmt"));
		const auto stamp = [&](const GameFiles& in, std::string_view name) { return in.StampOf(*in.Find(name)); };
		EXPECT_EQ(stamp(*now, "materials/lamp.vmt"), stamp(*files, "materials/lamp.vmt"));

		// one that isn't whole
		auto bytes = ReadFile(kept);
		for (const auto cut : {std::size_t(0), std::size_t(5), bytes.size() / 2, bytes.size() - 1})
		{
			WriteFile(kept, std::string_view(bytes).substr(0, cut));
			EXPECT_FALSE(GameFiles::Load(kept));
		}
		bytes[bytes.size() / 2] ^= 1;
		WriteFile(kept, std::string_view(bytes));
		EXPECT_FALSE(GameFiles::Load(kept));
	}

	TEST(EditorContent, BrokenPacksAreLeftOut)
	{
		Folder all;
		const auto [list, part] = fixtures::Vpk({{"materials/a.vmt", "UnlitGeneric {}"}, {"materials/b/c.vtf", fixtures::Vtf(4, 4, 1)}}, 5);
		const auto addon = fixtures::Gma("One", {{"materials/a.vmt", "UnlitGeneric {}"}, {"models/b.mdl", "IDST"}});
		const auto map = fixtures::Bsp({{"materials/a.vmt", "UnlitGeneric {}"}, {"models/b.mdl", "IDST"}});
		std::mt19937 dice(2);
		for (int i = 0; i < 300; ++i)
		{
			for (const auto kind : {GamePlace::Kind::Vpk, GamePlace::Kind::Gma, GamePlace::Kind::Map})
			{
				auto bytes = kind == GamePlace::Kind::Vpk ? list : kind == GamePlace::Kind::Gma ? addon : map;
				for (auto count = dice() % 6; count > 0; --count)
					bytes[dice() % bytes.size()] = static_cast<char>(dice());
				bytes.resize(dice() % 3 ? bytes.size() : dice() % bytes.size());
				all.Write("pak_dir.vpk", bytes);
				const auto files = GameFiles::Find(std::vector<GamePlace>{{all.path / "pak_dir.vpk", kind}, {all.path / "gone_dir.vpk", kind}});
				for (std::size_t file = 0; file < files->Count(); ++file)
					files->Read(file, 1000);
			}
		}
	}

	TEST(EditorContent, MaterialsAndTheirPictures)
	{
		Folder all;
		MakeGame(all);
		auto places = PlacesOf(all.path / "game");
		places.push_back({all.path / "workshop/content/4000/12/a.gma", GamePlace::Kind::Gma});
		const auto files = GameFiles::Find(places);
		EXPECT_EQ(MaterialSize(*files, "brick/wall"), (std::pair(64, 32)));
		EXPECT_EQ(MaterialSize(*files, "Lamp"), (std::pair(64, 32)));
		EXPECT_EQ(MaterialSize(*files, "gone"), (std::pair(0, 0)));
		EXPECT_EQ(MaterialSize(*files, "never/was"), (std::pair(0, 0)));
		EXPECT_EQ(ReadMaterial(*files, "lamp")->vmt.Get("$surfaceprop"), "metal");

		const auto file = all.path / "kept/pictures";
		const auto settle = [](MaterialPictures& pictures, const std::string& name) {
			for (int i = 0; i < 10000; ++i)
			{
				if (auto picture = pictures.Of(name))
					return picture;
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
			}
			return std::shared_ptr<const Picture>();
		};
		for (int start = 0; start < 2; ++start)
		{
			MaterialPictures pictures(file, 128, [] {});
			pictures.Use(files);
			const auto wall = settle(pictures, "brick/wall"), door = settle(pictures, "own/door"), gone = settle(pictures, "gone"), never = settle(pictures, "never/was");
			ASSERT_TRUE(wall && door && gone && never);
			EXPECT_EQ(wall->width, 64);
			EXPECT_EQ(wall->height, 32);
			EXPECT_FALSE(wall->clear);
			EXPECT_EQ(wall->pixels[0], 0x30);
			// the mip that's as big as it's drawn
			EXPECT_EQ(door->width, 128);
			EXPECT_TRUE(door->clear);
			EXPECT_EQ(door->pixels[2], 0x80);
			EXPECT_EQ(door->pixels[3], 0x80);
			EXPECT_TRUE(gone->missing);
			EXPECT_TRUE(never->missing);
			EXPECT_EQ(pictures.Bytes(), 64u * 32 * 4 + 128 * 128 * 4);
		}
		// one that's in the file isn't read from the game again, until it's another there
		PictureFile kept(file);
		EXPECT_TRUE(kept.Find("own/door", *files));
		all.Write("game/garrysmod/materials/own/door.vtf", fixtures::Vtf(16, 16, 0xffffffff));
		const auto now = GameFiles::Find(places, files.get());
		EXPECT_FALSE(kept.Find("own/door", *now));
		EXPECT_TRUE(kept.Find("brick/wall", *now));
		// another editor goes without
		PictureFile other(file);
		EXPECT_FALSE(other.Find("brick/wall", *now));
	}

	TEST(EditorContent, FillsTheLibraries)
	{
		Folder all;
		MakeGame(all);
		for (int start = 0; start < 2; ++start)
		{
			Editor editor;
			Store store;
			Content content({all.path / "game", "", all.path / "kept"}, [] {});
			content.Find();
			Settle(content, editor, store);
			EXPECT_EQ(*editor.libraries[0].items, (std::vector<std::string>{"brick/wall", "lamp", "own/door"}));
			EXPECT_EQ(*editor.libraries[1].items, std::vector<std::string>{"chair.mdl"});
			EXPECT_EQ(*editor.libraries[3].items, (std::vector<std::string>{"Doors.Any", "Doors.Open", "door/open.wav"}));
			EXPECT_EQ(content.SoundFileOf("Doors.Open"), "door/open.wav");
			EXPECT_EQ(content.SoundFileOf("Doors.Any"), "a.wav");
			EXPECT_EQ(content.SoundFileOf("*#Door\\Open.wav"), "door/open.wav");
			EXPECT_EQ(content.SizeOf("brick/wall"), (std::pair(64, 32)));
		}
	}

	TEST(EditorContent, WhatsPackedInTheMap)
	{
		Folder all;
		MakeGame(all);
		all.Write("town.bsp", fixtures::Bsp({{"materials/town/sign.vmt", "UnlitGeneric { $basetexture town/sign }"}, {"materials/town/sign.vtf", fixtures::Vtf(8, 4, 1)},
								  {"materials/maps/town/wall_wvt_patch.vmt", "x"}, {"materials/brick/wall.vmt", "UnlitGeneric { $basetexture town/sign }"}}));
		Editor editor;
		Store store;
		Content content({all.path / "game", "", all.path / "kept"}, [] {});
		content.UseMap(all.path / "town.bsp");
		content.Find();
		Settle(content, editor, store);
		EXPECT_EQ(*editor.libraries[0].items, (std::vector<std::string>{"brick/wall", "lamp", "own/door", "town/sign"}));
		// the map's comes first
		EXPECT_EQ(content.SizeOf("brick/wall"), (std::pair(8, 4)));
		content.UseMap({});
		Settle(content, editor, store);
		EXPECT_EQ(editor.libraries[0].items->size(), 3u);
		EXPECT_EQ(content.SizeOf("brick/wall"), (std::pair(64, 32)));
	}

	TEST(EditorContent, OggBecomesWav)
	{
		const auto file = ReadFile(GMX_EDITOR_FILES_DIR "/sine.ogg");
		const std::vector<std::uint8_t> ogg(file.begin(), file.end());
		const auto wav = WavOfOgg(ogg);
		ASSERT_TRUE(wav);
		// a quarter of a second, one channel at 8000 a second
		EXPECT_EQ(wav->size(), 44u + 2000 * 2);
		EXPECT_EQ(std::string(wav->begin(), wav->begin() + 4), "RIFF");
		int crossings = 0;
		std::int16_t last = 0;
		for (std::size_t at = 44; at + 1 < wav->size(); at += 2)
		{
			const auto sample = static_cast<std::int16_t>((*wav)[at] | (*wav)[at + 1] << 8);
			crossings += last < 0 && sample >= 0;
			last = sample;
		}
		EXPECT_NEAR(crossings, 110, 2);
		EXPECT_FALSE(WavOfOgg({}));
		EXPECT_FALSE(WavOfOgg(std::vector<std::uint8_t>(1000, 7)));
	}

	TEST(EditorBrowse, FoldersAndSearch)
	{
		for (const auto& library : Editor().libraries)
			EXPECT_TRUE(Browse(*library.items, {}).empty());
		const std::vector<std::string> items{"a/b/c/one", "a/two", "a-b/x", "brick/brickwall001a", "brick/wall_brick17", "plain"};
		EXPECT_EQ(FoldersOf(items), (std::vector<std::string>{"a", "a/b", "a/b/c", "a-b", "brick"}));
		const auto shown = [&](const BrowseChoice& choice) {
			const auto found = Browse(items, choice);
			return std::vector<std::string>(found.begin(), found.end());
		};
		EXPECT_EQ(shown({}).size(), 6u);
		EXPECT_EQ(shown({.folder = "a"}), (std::vector<std::string>{"a/b/c/one", "a/two"}));
		EXPECT_EQ(shown({.words = SearchWords("17 BRICK")}), std::vector<std::string>{"brick/wall_brick17"});
		EXPECT_EQ(shown({.loose = true}), std::vector<std::string>{"plain"});
		const Names used{"plain", "brick/gone"}, liked{"plain", "a/two"};
		EXPECT_EQ(shown({.used = &used}), (std::vector<std::string>{"brick/gone", "plain"}));
		EXPECT_EQ(shown({.used = &used, .liked = &liked}), std::vector<std::string>{"plain"});
	}

	TEST(EditorBrowse, WhatAMapHas)
	{
		Editor editor;
		OpenSample(editor);
		editor.entities.Add({"prop", {{"model", "Model", Property::Kind::Text, "", {}, "", FgdType::Studio}, {"skin", "Skin", Property::Kind::Text, "", {}, "", FgdType::Material}}, {}, {}, {}});
		Object object;
		object.id = Id::New();
		object.entity = std::make_shared<const Entity>(Entity{"prop", {{"model", "models/Lamps\\a.mdl"}, {"skin", "Materials/lamps/b.vmt"}, {"other", "c/d.vmt"}}, {}});
		editor.Map().Do("Add", [&](Document::Draft& draft) { draft.Put(object); });
		const auto& map = editor.Map().Objects();
		const auto materials = UsedNames(editor, 0).In(map);
		for (const char* name : {"brick/brickwall017a", "tools/toolstrigger", "lamps/b", "c/d"})
			EXPECT_TRUE(materials.contains(name)) << name;
		EXPECT_EQ(UsedNames(editor, 1).In(map), Names{"lamps/a.mdl"});
		EXPECT_TRUE(UsedNames(editor, 2).In(map).contains("func_door"));
		EXPECT_EQ(UsedNames(editor, 3).In(map), (Names{"doors/door_metal_large_open1.wav", "ambient/atmosphere/city_beacon_loop1.wav"}));
		EXPECT_EQ(LibraryName(3, "*#Ambient\\Rain.wav"), "ambient/rain.wav");
		EXPECT_EQ(LibraryName(3, "Doors.FullOpen1"), "Doors.FullOpen1");
		EXPECT_EQ(KeyValueOf(1, FgdType::Studio, "a.mdl"), "models/a.mdl");
		EXPECT_EQ(KeyValueOf(0, FgdType::Sprite, "a"), "a.vmt");
	}

	TEST(EditorContent, ModelsBecomeTheirKindOfProp)
	{
		constexpr std::array<float, 6> box{-8, -8, 0, 8, 8, 40};
		const auto classOf = [&](bool isStatic, std::string_view keyValues) {
			const auto mdl = fixtures::Mdl(isStatic, keyValues, box);
			const auto info = ModelInfoOf({reinterpret_cast<const std::uint8_t*>(mdl.data()), mdl.size()});
			return info ? std::string(PropClassOf(*info)) : "none";
		};
		constexpr std::string_view wood = "mdlkeyvalue\n{\nprop_data { \"base\" \"Wooden.Small\" } }\n";
		constexpr std::string_view both = "mdlkeyvalue { \"prop_data\" { \"base\" \"Metal\" \"allowstatic\" \"1\" } }";
		EXPECT_EQ(classOf(true, ""), "prop_static");
		EXPECT_EQ(classOf(false, ""), "prop_dynamic");
		EXPECT_EQ(classOf(true, wood), "prop_physics");
		EXPECT_EQ(classOf(false, both), "prop_physics");
		EXPECT_EQ(classOf(true, both), "prop_static");
		EXPECT_FALSE(ModelInfoOf(std::vector<std::uint8_t>(500)));

		Editor editor;
		OpenSample(editor);
		editor.window.modelInfo = [&](const std::string& model) -> std::optional<ModelInfo> {
			const auto mdl = fixtures::Mdl(false, wood, box);
			return model == "props/crate.mdl" ? ModelInfoOf({reinterpret_cast<const std::uint8_t*>(mdl.data()), mdl.size()}) : std::nullopt;
		};
		ViewState view;
		view.width = 800;
		view.height = 600;
		// down at the road
		view.camera.target = {0, -576, 0};
		view.camera.pitch = 89.0;
		view.camera.distance = 1000.0;
		editor.view = &view;
		Pointer at;
		at.view = &view;
		const auto count = editor.ObjectCount();
		Drop(editor, 1, "props/crate.mdl", at);
		EXPECT_EQ(editor.ObjectCount(), count + 1);
		const auto* prop = editor.Active();
		ASSERT_TRUE(prop && prop->entity);
		EXPECT_EQ(prop->entity->classname.Str(), "prop_physics");
		EXPECT_EQ(prop->entity->settings.front().first.Str() + "=" + prop->entity->settings.front().second.Str(), "model=models/props/crate.mdl");
		// it stands on it
		EXPECT_EQ(prop->placement.origin.z, 0.0);
		editor.commands.Run("edit.undo");
		EXPECT_EQ(editor.ObjectCount(), count);
	}

	/// How long it takes with everything GMX_EDITOR_GAME has, Garry's Mod's folder
	TEST(EditorContent, TheWholeGame)
	{
		const auto game = steps::TextFrom("GMX_EDITOR_GAME");
		if (game.empty())
			GTEST_SKIP();
		Folder kept;
		const auto clock = [start = std::chrono::steady_clock::now()]() mutable {
			const auto now = std::chrono::steady_clock::now();
			return std::chrono::duration<double, std::milli>(now - std::exchange(start, now)).count();
		};
		auto time = clock;
		for (const char* start : {"first", "second"})
		{
			Editor editor;
			Store store;
			time();
			Content content({game, "", kept.path}, [] {});
			content.Find();
			while (editor.libraries[0].items->empty() || editor.entities.All().empty())
			{
				content.Take(editor, store);
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
			}
			std::printf("%s start: all there after %.0f ms, ", start, time());
			while (content.Busy())
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
			std::printf("done after %.0f ms more, %zu files, %zu materials, %zu models, %zu sounds, %zu classes\n", time(), content.Files()->Count(), editor.libraries[0].items->size(),
				editor.libraries[1].items->size(), editor.libraries[3].items->size(), editor.entities.All().size());
			for (const char* typed : {"", "b", "brick", "brick wall 01"})
			{
				time();
				const auto found = Browse(*editor.libraries[0].items, {.words = SearchWords(typed)}).size();
				std::printf("  \"%s\" %.2f ms for %zu, ", typed, time(), found);
			}
			time();
			const auto folders = FoldersOf(*editor.libraries[0].items).size();
			std::printf("%zu folders %.1f ms\n", folders, time());
			MaterialPictures pictures(kept.path / "pictures", 128, [] {});
			pictures.Use(content.Files());
			const auto& all = *editor.libraries[0].items;
			for (const std::size_t from : {std::size_t(0), all.size() / 2, all.size() * 3 / 4})
			{
				time();
				const std::size_t seen = std::min<std::size_t>(all.size() - from, 60);
				for (std::size_t i = 0; i < seen; ++i)
				{
					while (!pictures.Of(all[from + i]))
						std::this_thread::sleep_for(std::chrono::milliseconds(1));
				}
				std::printf("  %zu pictures %.0f ms\n", seen, time());
			}
		}
	}
}
