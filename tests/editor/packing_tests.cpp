#include "game_fixtures.h"

#include "editor/packing.h"

#include <gtest/gtest.h>

namespace gmx::editor
{
	namespace
	{
		using fixtures::Folder;

		std::vector<std::string> Names(const GameFiles& files, const std::vector<std::size_t>& list)
		{
			std::vector<std::string> names;
			for (const auto file : list)
				names.emplace_back(files.Name(file));
			return names;
		}

		/// Two folders to look in, a texture that's in the second one, a model it has more of itself in and its pieces' name
		std::string Lamp()
		{
			auto mdl = fixtures::Mdl(true, "", {});
			const auto put = [&](std::size_t place, std::int32_t value) { std::memcpy(mdl.data() + place, &value, sizeof(value)); };
			const auto end = [&] { return static_cast<std::int32_t>(mdl.size()); };
			put(212, 2);
			put(216, end());
			const auto folders = mdl.size();
			mdl += std::string(8, '\0');
			put(folders, end());
			fixtures::PutText(mdl, "models\\Nowhere\\");
			put(folders + 4, end());
			fixtures::PutText(mdl, "models\\lamps\\");
			put(204, 1);
			put(208, end());
			const auto texture = mdl.size();
			mdl += std::string(64, '\0');
			put(texture, static_cast<std::int32_t>(mdl.size() - texture));
			fixtures::PutText(mdl, "Glass");
			put(336, 1);
			put(340, end());
			const auto more = mdl.size();
			mdl += std::string(8, '\0');
			put(more + 4, static_cast<std::int32_t>(mdl.size() - more));
			fixtures::PutText(mdl, "models/lamp_more.mdl");
			put(348, end());
			fixtures::PutText(mdl, "models/lamp_moves.ani");
			return mdl;
		}
	}

	TEST(EditorPacking, MarksAreInTheSettings)
	{
		Section settings;
		settings.sections.push_back({"world", {{"skyname", "painted"}}, {}});
		const auto before = settings;
		EXPECT_TRUE(PackedIn(settings).empty());
		SetPacked(settings, "models/b.mdl", true);
		SetPacked(settings, "materials/a.vmt", true);
		SetPacked(settings, "models/b.mdl", true);
		EXPECT_EQ(PackedIn(settings), (std::vector<std::string>{"materials/a.vmt", "models/b.mdl"}));
		EXPECT_TRUE(IsPacked(settings, "models/b.mdl"));
		EXPECT_FALSE(IsPacked(settings, "models/c.mdl"));
		SetPacked(settings, "materials/a.vmt", false);
		SetPacked(settings, "models/c.mdl", false);
		SetPacked(settings, "models/b.mdl", false);
		EXPECT_EQ(settings, before);
	}

	TEST(EditorPacking, TakesWhatTheyNeed)
	{
		const Folder all;
		const auto [list, part] = fixtures::Vpk({{"materials/brick/wall.vmt", "LightmappedGeneric { $basetexture brick/wall }"}, {"materials/brick/wall.vtf", "VTF"},
			{"materials/sheet.vtf", "VTF of the game"}});
		all.Write("game/garrysmod/garrysmod_dir.vpk", list);
		all.Write("game/garrysmod/garrysmod_000.vpk", part);
		const auto [otherList, otherPart] = fixtures::Vpk({{"materials/css/crate.vtf", "VTF"}});
		all.Write("cstrike/cstrike_pak_dir.vpk", otherList);
		all.Write("cstrike/cstrike_pak_000.vpk", otherPart);
		all.Write("game/garrysmod/cfg/mount.cfg", "\"mountcfg\" { \"cstrike\" \"" + (all.path / "cstrike").generic_string() + "\" }");
		const auto addon = [&](const std::string& name, std::string_view text) { all.Write("game/garrysmod/addons/mine/" + name, text); };
		addon("materials/ground/mud.vmt", "// \"$basetexture\" \"unused\"\n\"WorldVertexTransition\" { \"$basetexture\" \"Ground\\Mud\" \"$basetexture2\" \"brick/wall\" \"$detail\" \"css/crate\" "
			"\"$surfaceprop\" \"unused\" \"$bottommaterial\" \"ground/under\" Proxies { AnimatedTexture { animatedtexturevar $basetexture } } }");
		addon("materials/ground/mud.vtf", "VTF");
		addon("materials/ground/under.vmt", "patch { include \"materials/ground/base.vmt\" insert { $normalmap ground/under_n.vtf } }");
		addon("materials/ground/under_n.vtf", "VTF");
		addon("materials/ground/base.vmt", "Water { $bottommaterial ground/mud }");
		addon("materials/unused.vtf", "VTF");
		for (const char* side : {"up", "dn", "lf", "rt", "ft", "bk"})
			addon(std::string("materials/skybox/dusk") + side + ".vmt", "UnlitGeneric {}");
		all.Write("workshop/content/4000/12/a.gma", fixtures::Gma("Lamps", {{"models/lamp.mdl", Lamp()}, {"models/lamp.vvd", "x"}, {"models/lamp.dx90.vtx", "x"},
			{"models/lamp.phy", "break { \"model\" \"lamp_piece\" }"}, {"models/lamp_piece.mdl", "IDST"}, {"models/lamp_more.mdl", "IDST"}, {"models/lamp_moves.ani", "x"},
			{"models/other.mdl", "IDST"}, {"materials/models/lamps/glass.vmt", "VertexLitGeneric { $basetexture models/lamps/glass }"}, {"materials/models/lamps/glass.vtf", "VTF"},
			{"sound/buzz.wav", "RIFF"}}));
		std::filesystem::create_directories(all.path / "steam/common");
		std::filesystem::rename(all.path / "game", all.path / "steam/common/game");
		std::filesystem::rename(all.path / "workshop", all.path / "steam/workshop");
		const auto files = GameFiles::Find(PlacesOf(all.path / "steam/common/game"));

		const auto found = [&](std::vector<std::string> marked) { return FindFilesToPack(*files, marked); };
		const auto mud = found({"materials/ground/mud.vmt"});
		EXPECT_EQ(Names(*files, mud.files), (std::vector<std::string>{"materials/ground/base.vmt", "materials/ground/mud.vmt", "materials/ground/mud.vtf", "materials/ground/under.vmt",
			"materials/ground/under_n.vtf"}));
		EXPECT_EQ(Names(*files, mud.others), std::vector<std::string>{"materials/css/crate.vtf"});
		EXPECT_TRUE(mud.missing.empty());

		const auto lamp = found({"models/lamp.mdl", "sound/buzz.wav", "models/gone.mdl"});
		EXPECT_EQ(Names(*files, lamp.files), (std::vector<std::string>{"materials/models/lamps/glass.vmt", "materials/models/lamps/glass.vtf", "models/lamp.dx90.vtx", "models/lamp.mdl",
			"models/lamp.phy", "models/lamp.vvd", "models/lamp_more.mdl", "models/lamp_moves.ani", "models/lamp_piece.mdl", "sound/buzz.wav"}));
		EXPECT_EQ(lamp.missing, std::vector<std::string>{"models/gone.mdl"});

		EXPECT_EQ(found({"materials/skybox/duskup.vmt"}).files.size(), 6u);
		EXPECT_TRUE(found({"materials/brick/wall.vmt"}).files.empty());
	}

	TEST(EditorPacking, WhatTheGameHasInsteadStaysOut)
	{
		const Folder all;
		const auto [list, part] = fixtures::Vpk({{"materials/sheet.vmt", "UnlitGeneric { $basetexture sheet }"}, {"materials/sheet.vtf", "VTF"}});
		all.Write("garrysmod/garrysmod_dir.vpk", list);
		all.Write("garrysmod/garrysmod_000.vpk", part);
		// the game looks in its VPK first
		all.Write("garrysmod/materials/sheet.vtf", "VTF, another one");
		all.Write("garrysmod/materials/own.vtf", "VTF");
		const auto files = GameFiles::Find(PlacesOf(all.path));
		const std::vector<std::string> marked{"materials/sheet.vmt", "materials/own.vtf"};
		EXPECT_EQ(Names(*files, FindFilesToPack(*files, marked).files), std::vector<std::string>{"materials/own.vtf"});
	}
}
