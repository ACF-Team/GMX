#pragma once

#include <array>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <vector>

// A VTF texture's image: its first frame, face and slice, every mip level. Block compressed formats stay compressed;
// the rest become 8-bit BGRA, the order D3D9's A8R8G8B8 keeps in memory

namespace gmx::world
{
	enum class TexelFormat
	{
		Bgra8,
		Dxt1,
		Dxt3,
		Dxt5,
	};

	struct Texture
	{
		int width = 0;
		int height = 0;
		TexelFormat format = TexelFormat::Bgra8;
		/// Largest first
		std::vector<std::vector<std::uint8_t>> mips;
		/// The VTF's flags (TEXTUREFLAGS_*)
		std::uint32_t flags = 0;
	};

	/// With most, only the smallest mip levels up to the first with a side that long. The texture is as big as that one, and
	/// the file's start is enough
	std::expected<Texture, std::string> ParseVtf(std::span<const std::uint8_t> vtf, int most = 0);
	/// Width and height, from its first 64 bytes. 0 0 when it isn't one
	std::array<int, 2> VtfSize(std::span<const std::uint8_t> vtf);

	/// The first mip as 8-bit BGRA
	std::vector<std::uint8_t> Decoded(const Texture& texture);

	/// A rectangle of it, 0 to 1 across: its mean linear colour where it's opaque (half or more), and how much of it is
	std::array<float, 4> MeanColour(const Texture& texture, float u0, float v0, float u1, float v1);

	/// Bytes in one mip of width by height
	std::size_t MipBytes(TexelFormat format, int width, int height);
}
