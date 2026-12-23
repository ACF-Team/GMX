#include "editor/height_picture.h"

#include "miniz.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <vector>

namespace gmx::editor
{
	namespace
	{
		constexpr std::uint32_t MostSide = 32768;

		std::uint32_t BigEndian(const std::uint8_t* from)
		{
			return std::uint32_t(from[0]) << 24 | std::uint32_t(from[1]) << 16 | std::uint32_t(from[2]) << 8 | from[3];
		}
	}

	std::expected<HeightPicture, std::string> ReadPng(std::span<const std::uint8_t> bytes)
	{
		constexpr std::uint8_t Start[] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
		if (bytes.size() < 33 || std::memcmp(bytes.data(), Start, sizeof(Start)) != 0)
			return std::unexpected("Not a PNG");
		std::uint32_t width = 0, height = 0;
		int bits = 0, kind = 0;
		std::vector<std::uint8_t> packed;
		for (std::size_t at = 8; at + 12 <= bytes.size();)
		{
			const std::size_t size = BigEndian(bytes.data() + at);
			const auto* name = bytes.data() + at + 4;
			const auto* data = name + 4;
			if (size > bytes.size() - at - 12)
				return std::unexpected("The PNG isn't whole");
			if (!std::memcmp(name, "IHDR", 4) && size >= 13)
			{
				width = BigEndian(data);
				height = BigEndian(data + 4);
				bits = data[8];
				kind = data[9];
				if (data[12])
					return std::unexpected("Interlaced PNGs can't be read");
			}
			else if (!std::memcmp(name, "IDAT", 4))
				packed.insert(packed.end(), data, data + size);
			else if (!std::memcmp(name, "IEND", 4))
				break;
			at += size + 12;
		}
		// grey, colours, grey with alpha, colours with alpha
		const std::size_t channels = kind == 0 ? 1 : kind == 2 ? 3 : kind == 4 ? 2 : kind == 6 ? 4 : 0;
		if (!channels || (bits != 8 && bits != 16))
			return std::unexpected("Only 8 and 16 bit PNGs without a palette can be read");
		if (!width || !height || width > MostSide || height > MostSide)
			return std::unexpected("The PNG is too big");
		const std::size_t pixel = channels * static_cast<std::size_t>(bits / 8), row = pixel * width;
		std::vector<std::uint8_t> rows((row + 1) * height);
		if (tinfl_decompress_mem_to_mem(rows.data(), rows.size(), packed.data(), packed.size(), TINFL_FLAG_PARSE_ZLIB_HEADER) != rows.size())
			return std::unexpected("The PNG is broken");
		HeightPicture picture{static_cast<int>(width), static_cast<int>(height), std::vector<std::uint16_t>(static_cast<std::size_t>(width) * height)};
		const std::vector<std::uint8_t> none(row);
		for (std::size_t y = 0; y < height; ++y)
		{
			auto* line = rows.data() + y * (row + 1);
			const int filter = *line++;
			const auto* above = y ? line - row - 1 : none.data();
			for (std::size_t i = 0; i < row; ++i)
			{
				const int left = i >= pixel ? line[i - pixel] : 0, up = above[i], corner = i >= pixel ? above[i - pixel] : 0;
				int guess = 0;
				if (filter == 1)
					guess = left;
				else if (filter == 2)
					guess = up;
				else if (filter == 3)
					guess = (left + up) / 2;
				else if (filter == 4)
				{
					const int sum = left + up - corner, a = std::abs(sum - left), b = std::abs(sum - up), c = std::abs(sum - corner);
					guess = a <= b && a <= c ? left : b <= c ? up : corner;
				}
				line[i] = static_cast<std::uint8_t>(line[i] + guess);
			}
			for (std::size_t x = 0; x < width; ++x)
			{
				const auto* from = line + x * pixel;
				picture.values[y * width + x] = static_cast<std::uint16_t>(bits == 16 ? from[0] << 8 | from[1] : from[0] * 257);
			}
		}
		return picture;
	}

	std::expected<HeightPicture, std::string> ReadHeightPicture(const std::filesystem::path& file)
	{
		std::ifstream in(file, std::ios::binary);
		if (!in)
			return std::unexpected("The image can't be opened");
		const std::vector<char> read{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
		const auto* data = reinterpret_cast<const std::uint8_t*>(read.data());
		if (read.size() >= 8 && data[0] == 0x89 && data[1] == 'P')
			return ReadPng({data, read.size()});
		const auto side = static_cast<std::size_t>(std::llround(std::sqrt(static_cast<double>(read.size() / 2))));
		if (side < 2 || side > MostSide || side * side * 2 != read.size())
			return std::unexpected("RAW images are 16 bit and as wide as they're high");
		HeightPicture picture{static_cast<int>(side), static_cast<int>(side), std::vector<std::uint16_t>(side * side)};
		for (std::size_t i = 0; i < picture.values.size(); ++i)
			picture.values[i] = static_cast<std::uint16_t>(data[i * 2] | data[i * 2 + 1] << 8);
		return picture;
	}
}
