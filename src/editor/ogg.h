#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <stop_token>
#include <vector>

namespace gmx::editor
{
	/// An Ogg Vorbis sound as a .wav file with 16 bits a sample, its first ten minutes or 128 MB. None when it isn't one or was
	/// stopped
	std::optional<std::vector<std::uint8_t>> WavOfOgg(std::span<const std::uint8_t> ogg, const std::stop_token& stop = {});
}
