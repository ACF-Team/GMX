#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace gmx::engine
{
	/// A file through the game's own file system's search paths: VPKs, mounted content and the map's pakfile. Nullopt when
	/// it isn't there or doesn't read whole
	std::optional<std::vector<std::uint8_t>> ReadGameFile(const std::string& name);
	/// size bytes of one from offset. Nullopt when they aren't all there
	std::optional<std::vector<std::uint8_t>> ReadGameFile(const std::string& name, std::size_t offset, std::size_t size);
}
