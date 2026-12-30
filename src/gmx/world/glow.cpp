#include "gmx/world/glow.h"

#include "gmx/world/vtf.h"

#include <algorithm>
#include <cmath>
#include <string_view>

namespace gmx::world
{
	namespace shared
	{
		namespace
		{
			using uint = std::uint32_t;
			using std::floor;
			using std::max;
#include "stdshader/shaders/gmx_glow_shared.slang"
		}
	}

	namespace
	{
		/// Any of a colour over this glows, in 255ths
		constexpr int Glowing = 8;
		/// The biggest mip the mean is taken from. The far off walls next to a box are drawn from ones about as small
		constexpr int MeanSize = 16;

		/// As the GPU reads it
		double Linear(std::uint8_t channel)
		{
			const double c = channel / 255.0;
			return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
		}

		std::string TextureName(std::string_view value)
		{
			auto name = Normalized(value);
			if (name.starts_with("materials/"))
				name.erase(0, std::string_view("materials/").size());
			if (name.ends_with(".vtf"))
				name.resize(name.size() - std::string_view(".vtf").size());
			return name;
		}

		bool Glows(const std::uint8_t* texel) { return std::max({texel[0], texel[1], texel[2]}) > Glowing; }

		/// The alpha of what glows in each of that many squares, empty where one has two
		std::vector<std::uint8_t> AlphasIn(const std::vector<std::uint8_t>& texels, int width, int height, int across, int down)
		{
			std::vector<int> found(static_cast<std::size_t>(across) * down, -1);
			for (int y = 0; y < height; ++y)
			{
				for (int x = 0; x < width; ++x)
				{
					const auto* texel = &texels[(static_cast<std::size_t>(y) * width + x) * 4];
					auto& alpha = found[static_cast<std::size_t>(y * down / height) * across + x * across / width];
					if (!Glows(texel) || alpha == texel[3])
						continue;
					if (alpha >= 0)
						return {};
					alpha = texel[3];
				}
			}
			std::vector<std::uint8_t> alphas(found.size());
			std::ranges::transform(found, alphas.begin(), [](int alpha) { return static_cast<std::uint8_t>(std::max(alpha, 0)); });
			return alphas;
		}

		/// How many windows its glowing rows go through, on average
		double WindowsAlong(const std::vector<std::uint8_t>& texels, int length, int rows, std::ptrdiff_t next, std::ptrdiff_t nextRow)
		{
			double runs = 0.0, glowing = 0.0;
			for (int row = 0; row < rows; ++row)
			{
				const auto* at = texels.data() + row * nextRow;
				bool glows = false;
				// another repeat's are other windows
				int count = 1;
				for (int i = 0; i < length; ++i)
				{
					const auto* texel = at + i * next;
					glows = glows || Glows(texel);
					count += i > 0 && texel[3] != texel[3 - next];
				}
				if (!glows)
					continue;
				runs += count;
				++glowing;
			}
			return glowing > 0.0 ? runs / glowing : 1.0;
		}
	}

	namespace
	{
		void MeasureWindows(const std::vector<std::uint8_t>& texels, int width, int height, GlowMask& mask)
		{
			static const auto linear = [] {
				std::array<float, 256> table{};
				for (std::size_t i = 0; i < table.size(); ++i)
					table[i] = static_cast<float>(Linear(static_cast<std::uint8_t>(i)));
				return table;
			}();
			const int across = std::max(static_cast<int>(std::lround(mask.windows[0])), 1), down = std::max(static_cast<int>(std::lround(mask.windows[1])), 1);
			if (across > width || down > height || across * down > GlowWindows)
				return;
			mask.grid = {across, down};
			for (int row = 0; row < down; ++row)
			{
				for (int column = 0; column < across; ++column)
				{
					auto& cell = mask.cells.emplace_back();
					const int x0 = column * width / across, x1 = (column + 1) * width / across, y0 = row * height / down, y1 = (row + 1) * height / down;
					// what glows most says whose it is
					int brightest = -1;
					for (int y = y0; y < y1; ++y)
					{
						for (int x = x0; x < x1; ++x)
						{
							const auto* texel = &texels[(static_cast<std::size_t>(y) * width + x) * 4];
							for (std::size_t channel = 0; channel < 3; ++channel)
								cell.colour[channel] += linear[texel[2 - channel]];
							if (const int bright = texel[0] + texel[1] + texel[2]; bright > brightest)
							{
								brightest = bright;
								cell.alpha = texel[3];
							}
						}
					}
					for (auto& channel : cell.colour)
						channel /= static_cast<float>((x1 - x0) * (y1 - y0));
				}
			}
		}
	}

	std::optional<Glow> ReadGlow(const Vmt& vmt)
	{
		const auto mask = vmt.Get("$selfillummask");
		if (!mask || mask->empty())
			return std::nullopt;
		Glow glow;
		glow.mask = TextureName(*mask);
		glow.tint = vmt.Colour("$selfillumtint").value_or(glow.tint);
		glow.brightness = static_cast<float>(std::clamp(vmt.Number("$gmx_glow").value_or(1.0), 0.0, 1024.0));
		glow.farShare = static_cast<float>(std::clamp(vmt.Number("$gmx_glowfar").value_or(1.0), 0.0, 16.0));
		glow.light = static_cast<float>(std::clamp(vmt.Number("$gmx_glowlight").value_or(0.0), 0.0, 65536.0));
		return glow;
	}

	std::expected<GlowMask, std::string> MeasureGlowMask(std::span<const std::uint8_t> vtf)
	{
		auto small = ParseVtf(vtf, MeanSize);
		if (!small)
			return std::unexpected(small.error());
		auto whole = ParseVtf(vtf);
		if (!whole)
			return std::unexpected(whole.error());
		GlowMask mask;
		const auto mean = Decoded(*small);
		for (std::size_t i = 0; i < mean.size(); i += 4)
		{
			for (std::size_t channel = 0; channel < 3; ++channel)
				mask.mean[channel] += static_cast<float>(Linear(mean[i + 2 - channel]));
		}
		for (auto& channel : mask.mean)
			channel /= static_cast<float>(std::max<std::size_t>(mean.size() / 4, 1));
		const auto texels = Decoded(*whole);
		const std::ptrdiff_t across = 4, down = across * whole->width;
		mask.windows = {static_cast<float>(WindowsAlong(texels, whole->width, whole->height, across, down)),
			static_cast<float>(WindowsAlong(texels, whole->height, whole->width, down, across))};
		// the fewest that do
		for (int count = 1; count <= GlowSquares && mask.alphas.empty(); count *= 2)
		{
			for (int columns = 1; columns <= count && mask.alphas.empty(); columns *= 2)
			{
				if (columns > whole->width || count / columns > whole->height)
					continue;
				mask.squares = {columns, count / columns};
				mask.alphas = AlphasIn(texels, whole->width, whole->height, columns, count / columns);
			}
		}
		if (mask.alphas.empty())
			mask.squares = {};
		MeasureWindows(texels, whole->width, whole->height, mask);
		return mask;
	}

	float GlowNumber(int x, int y, std::uint32_t window, std::uint32_t wall)
	{
		return shared::GmxGlowNumber(x, y, window, wall);
	}

	FarGlow ReadFarGlow(const float (&texel)[2], std::uint32_t colour)
	{
		// building.lua's glowing
		constexpr int Materials = 4096;
		FarGlow far;
		if (!(texel[0] >= 1.0f && texel[0] < static_cast<float>(Materials) * Materials && texel[1] > 0.0f))
			return far;
		const int both = static_cast<int>(texel[0]);
		const float second = static_cast<float>(colour >> 24) / 255.0f;
		far.materials = {both % Materials - 1, both / Materials - 1};
		far.above = static_cast<int>(std::min(std::floor(texel[1] / 2.0f), 255.0f));
		const float share = std::fmod(texel[1], 2.0f);
		far.shares = {share * (1.0f - second), share * second};
		return far;
	}

	float FarGlowTexel(int glow, float share)
	{
		return static_cast<float>(glow) + 0.25f + 0.5f * std::sqrt(std::clamp(share / shared::GmxGlowFarMost, 0.0f, 1.0f));
	}

	float FarGlowShare(float texel)
	{
		return shared::GmxGlowFarShare(texel);
	}
}
