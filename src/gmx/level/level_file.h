#pragma once

#include "gmx/level/level.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

// A GMX map's file, however it's read: the engine's file system in the game, the disk elsewhere

namespace gmx::level
{
	/// Reads a stretch of the file. False when it doesn't read whole
	using FileReader = std::function<bool(std::uint64_t offset, std::size_t length, std::vector<std::uint8_t>& out)>;

	/// Its header and what of its game lump leads to its GMX directory, the directory last: another map's is different.
	/// Empty for a file that isn't a GMX map
	std::vector<std::uint8_t> FileFingerprint(const FileReader& read);

	/// Whether the map with that fingerprint is lit live, from its WORLD lump alone
	bool FileIsLitLive(const std::vector<std::uint8_t>& fingerprint, const FileReader& read);

	/// The level in the file, each of its lumps read as it's wanted and let go of. later reads the same file for as long as
	/// the level's there, on any thread, and is false once it's changed
	std::expected<std::shared_ptr<Level>, std::string> LoadFile(const std::string& name, const std::vector<std::uint8_t>& fingerprint, const FileReader& read,
		FileReader later, LightRange range = LightRange::None, VertexUse use = VertexUse::Drawn);

	/// From the disk
	std::expected<std::shared_ptr<Level>, std::string> LoadFile(const std::filesystem::path& path, LightRange range = LightRange::None);
}
