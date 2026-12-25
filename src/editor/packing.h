#pragma once

#include "editor/game_files.h"
#include "editor/section.h"

#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The files a map takes with it into its .bsp. They're marked one by one, and kept by name in the map's settings

namespace gmx::editor
{
	enum class Origin
	{
		/// Everyone with Garry's Mod has it
		Game,
		/// Of another game that's mounted
		OtherGame,
		Addon,
	};
	Origin OriginOf(const GamePlace& place);

	/// "materials/brick/wall.vmt", all marked ones in order
	std::vector<std::string> PackedIn(const Section& settings);
	bool IsPacked(const Section& settings, std::string_view file);
	void SetPacked(Section& settings, std::string_view file, bool packed);

	struct FilesToPack
	{
		/// In order of their names
		std::vector<std::size_t> files;
		/// Those of other games, which stay out
		std::vector<std::size_t> others;
		/// Marked ones that aren't anywhere
		std::vector<std::string> missing;
	};
	/// These and what they need: a material's textures, a model's parts and materials. Not what's the game's
	FilesToPack FindFilesToPack(const GameFiles& files, std::span<const std::string> marked);
}
