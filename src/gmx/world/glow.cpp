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
					glows = glows || std::max({texel[0], texel[1], texel[2]}) > Glowing;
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

	std::optional<Glow> ReadGlow(const Vmt& vmt)
	{
		const auto mask = vmt.Get("$selfillummask");
		if (!mask || mask->empty())
			return std::nullopt;
		Glow glow;
		glow.mask = TextureName(*mask);
		glow.tint = vmt.Colour("$selfillumtint").value_or(glow.tint);
		glow.brightness = static_cast<float>(std::clamp(vmt.Number("$gmx_glow").value_or(1.0), 0.0, 1024.0));
		glow.light = static_cast<float>(std::clamp(vmt.Number("$gmx_glowlight").value_or(0.0), 0.0, 65536.0));
		glow.group = Normalized(vmt.Get("$gmx_glowgroup").value_or(""));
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
