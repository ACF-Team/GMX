#include "editor/ogg.h"

#define STB_VORBIS_HEADER_ONLY
#include "stb_vorbis.c"

#include <algorithm>
#include <climits>
#include <cstring>
#include <memory>

namespace gmx::editor
{
	std::optional<std::vector<std::uint8_t>> WavOfOgg(std::span<const std::uint8_t> ogg, const std::stop_token& stop)
	{
		if (ogg.size() > INT_MAX)
			return std::nullopt;
		// real ones need a tenth of it, broken ones any amount
		std::vector<char> memory(std::size_t(8) << 20);
		const stb_vorbis_alloc room{memory.data(), static_cast<int>(memory.size())};
		int error = 0;
		const std::unique_ptr<stb_vorbis, decltype([](stb_vorbis* file) { stb_vorbis_close(file); })> file(
			stb_vorbis_open_memory(ogg.data(), static_cast<int>(ogg.size()), &error, &room));
		if (!file)
			return std::nullopt;
		const auto info = stb_vorbis_get_info(file.get());
		// sounds have one or two channels
		const int channels = std::min(info.channels, 2);
		constexpr unsigned fastest = 192000, longest = 600;
		if (channels < 1 || info.sample_rate < 1 || info.sample_rate > fastest)
			return std::nullopt;
		constexpr std::size_t headerSize = 44, frames = 4096;
		const auto most = std::min(std::size_t(128) << 20, headerSize + std::size_t(longest) * info.sample_rate * static_cast<std::size_t>(channels) * 2);
		std::vector<std::uint8_t> wav(headerSize);
		std::vector<short> samples(frames * static_cast<std::size_t>(channels));
		while (wav.size() < most)
		{
			const int read = stb_vorbis_get_samples_short_interleaved(file.get(), channels, samples.data(), static_cast<int>(samples.size()));
			if (stop.stop_requested())
				return std::nullopt;
			if (read <= 0)
				break;
			const auto* bytes = reinterpret_cast<const std::uint8_t*>(samples.data());
			wav.insert(wav.end(), bytes, bytes + static_cast<std::size_t>(read) * static_cast<std::size_t>(channels) * 2);
		}
		const auto put = [&](std::size_t at, auto value) { std::memcpy(wav.data() + at, &value, sizeof(value)); };
		const auto size = static_cast<std::uint32_t>(wav.size() - headerSize), frame = static_cast<std::uint32_t>(channels) * 2;
		std::memcpy(wav.data(), "RIFF", 4);
		put(4, size + 36);
		std::memcpy(wav.data() + 8, "WAVEfmt ", 8);
		put(16, std::uint32_t(16));
		put(20, std::uint16_t(1));
		put(22, static_cast<std::uint16_t>(channels));
		put(24, static_cast<std::uint32_t>(info.sample_rate));
		put(28, static_cast<std::uint32_t>(info.sample_rate) * frame);
		put(32, static_cast<std::uint16_t>(frame));
		put(34, std::uint16_t(16));
		std::memcpy(wav.data() + 36, "data", 4);
		put(40, size);
		return wav;
	}
}
