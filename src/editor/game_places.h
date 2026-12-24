#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace gmx::editor
{
	/// Somewhere files are
	struct GamePlace
	{
		enum class Kind : std::uint8_t
		{
			Folder,
			/// Its _dir.vpk
			Vpk,
			Gma,
			/// A .bsp, for what's packed in it
			Map,
		};

		std::filesystem::path path;
		Kind kind = Kind::Folder;
		/// The addon it is, empty for the game itself. A .gma's own name when it's read
		std::string addon = {};

		bool operator==(const GamePlace&) const = default;
	};

	/// All that Garry's Mod in this folder mounts, the first one first: its own, addons, the workshop's, other games'
	std::vector<GamePlace> PlacesOf(const std::filesystem::path& game);
}
