#include "gmx/world/ground_look.h"

#include <algorithm>
#include <cmath>
#include <string_view>

namespace gmx::world
{
	namespace
	{
		float Hash(std::uint32_t x, std::uint32_t y, std::uint32_t seed)
		{
			std::uint32_t h = x * 0x1F123BB5u ^ y * 0x5F356495u ^ seed * 0x9E3779B9u;
			h = (h ^ (h >> 15)) * 0x2C1B3C6Du;
			h = (h ^ (h >> 12)) * 0x297A2D39u;
			h ^= h >> 15;
			return static_cast<float>(h >> 8) * (1.0f / 16777216.0f);
		}

		float Octave(double x, double y, std::uint32_t seed)
		{
			double fx = std::floor(x), fy = std::floor(y);
			auto cell = [](double v) { return static_cast<std::uint32_t>(static_cast<std::int64_t>(v)) & (GroundNoiseCells - 1); };
			auto x0 = cell(fx), y0 = cell(fy), x1 = cell(fx + 1.0), y1 = cell(fy + 1.0);
			auto u = static_cast<float>(x - fx), v = static_cast<float>(y - fy);
			u = u * u * (3.0f - 2.0f * u);
			v = v * v * (3.0f - 2.0f * v);
			return std::lerp(std::lerp(Hash(x0, y0, seed), Hash(x1, y0, seed), u), std::lerp(Hash(x0, y1, seed), Hash(x1, y1, seed), u), v);
		}
	}

	GroundLook ReadGroundLook(const Vmt& vmt)
	{
		GroundLook look;
		auto number = [&](std::string_view key, float& value, double low, double high) {
			if (auto n = vmt.Number(key))
				value = static_cast<float>(std::clamp(*n, low, high));
		};
		number("%groundscale", look.scale, 0.001, 1024.0);
		number("%groundpatches", look.patches, 0.0, 1.0);
		number("%groundpatchsize", look.patchSize, 1.0, 1e7);
		number("%groundrelief", look.relief, -256.0, 256.0);
		number("%groundtintsize", look.tintSize, 1.0, 1e7);
		number("%detailground", look.detailGround, 0.0, 1.0);
		number("%detailsize", look.detailSize, 0.05, 20.0);
		if (auto n = vmt.Number("%groundbreakup"))
			look.breakup = *n != 0.0;
		look.tints[0] = vmt.Colour("%groundtint1").value_or(look.tints[0]);
		look.tints[1] = vmt.Colour("%groundtint2").value_or(look.tints[0]);
		look.detailTint = vmt.Colour("%detailtint").value_or(look.detailTint);
		return look;
	}

	double GroundNoisePlace(double along, double size)
	{
		double cells = along / size;
		return cells - std::floor(cells / GroundNoiseCells) * GroundNoiseCells;
	}

	float GroundNoise(double x, double y, std::uint32_t seed)
	{
		return Octave(x, y, seed) * 0.5f + Octave(x * 2.0, y * 2.0, seed + 1) * 0.25f + Octave(x * 4.0, y * 4.0, seed + 2) * 0.15f +
			Octave(x * 8.0, y * 8.0, seed + 3) * 0.1f;
	}

	float GroundPatch(float weight, float noise, float patches)
	{
		// how much of the noise is under this, so a share covers as much ground as it says
		float under = 1.0f / (1.0f + std::exp(-(noise - 0.5f) * 13.0f));
		float t = std::clamp((under - (1.0f - weight) * 1.1f + 0.1f) * 10.0f, 0.0f, 1.0f);
		return std::lerp(weight, t * t * (3.0f - 2.0f * t), patches);
	}
}
