#pragma once

#include "editor/terrain.h"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <span>
#include <string>

namespace gmx::editor
{
	/// A greyscale PNG, a coloured one by its red, or RAW: 16 bit numbers, low byte first, as wide as it's high
	std::expected<HeightPicture, std::string> ReadHeightPicture(const std::filesystem::path& file);
	std::expected<HeightPicture, std::string> ReadPng(std::span<const std::uint8_t> bytes);
}
