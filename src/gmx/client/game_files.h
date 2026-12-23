#pragma once

#include "gmx/world/vmt.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The files a level is drawn from, as the host reads them (client/draw_host.h)

namespace gmx::client
{
	using world::Normalized;

	/// Nullopt when it isn't there or doesn't read whole
	std::optional<std::vector<std::uint8_t>> ReadGameFile(const std::string& name);

	/// A material's keys, a patch's with what it includes. path is the file's, as "materials/x.vmt"
	std::optional<world::Vmt> LoadVmt(const std::string& path);

	/// A colour as "[r g b]", or "{r g b}" from 0 to 255
	std::optional<std::array<float, 3>> ColourOf(std::string_view value);
}
