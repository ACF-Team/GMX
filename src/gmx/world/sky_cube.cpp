#include "gmx/world/sky_cube.h"

#include "gmx/world/air_light.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <memory>
#include <numbers>

namespace gmx::world
{
	namespace
	{
		using math::Vector3d;

		/// What the ground gives back of the light on it, as earth and grass do
		constexpr Vector3d Ground{0.13, 0.12, 0.08};
		/// A cubemap taken by day has the sun this far up at least, as a sine
		constexpr double DaySun = 0.5;

		// vtf.h
		constexpr std::uint32_t ClampS = 0x4, ClampT = 0x8, NoLod = 0x200, EnvMap = 0x4000;
		constexpr std::int32_t Bgra8888 = 12, Rgba16161616F = 24;
		constexpr std::size_t HeaderSize = 88;
		/// Before version 7.5 there's a sphere map after the sides
		constexpr int Faces = 7;

		Vector3d Times(const Vector3d& a, const Vector3d& b) { return {a.x * b.x, a.y * b.y, a.z * b.z}; }

		/// air_march.glsl's Film
		Vector3d Film(Vector3d light)
		{
			const double mean = (light.x + light.y + light.z) / 3.0;
			for (std::size_t k = 0; k < 3; ++k)
				light[k] = 0.78 * (1.0 - std::exp(-0.33 * std::pow(std::max(light[k] * 0.9 + mean * 0.1, 0.0) / 0.27, 1.45) / 0.78));
			const double third = (light.x + light.y + light.z) / 3.0;
			for (std::size_t k = 0; k < 3; ++k)
				light[k] = (light[k] - 0.08 * third) / 0.92;
			const double bright = light.x * 0.2126 + light.y * 0.7152 + light.z * 0.0722;
			for (std::size_t k = 0; k < 3; ++k)
				light[k] = std::max(bright + (light[k] - bright) * 1.22, 0.0);
			return light;
		}

		/// Direct3D's cube sides, +x -x +y -y +z -z, from -1 to 1 right and down
		Vector3d WayTo(int side, double s, double t)
		{
			switch (side)
			{
			case 0: return {1.0, -t, -s};
			case 1: return {-1.0, -t, s};
			case 2: return {s, 1.0, t};
			case 3: return {s, -1.0, -t};
			case 4: return {s, -t, 1.0};
			default: return {-s, -t, -1.0};
			}
		}

		std::uint16_t ToHalf(double value)
		{
			const auto bits = std::bit_cast<std::uint32_t>(static_cast<float>(std::clamp(value, 0.0, 65504.0)));
			const int exponent = static_cast<int>(bits >> 23 & 255) - 112;
			return exponent <= 0 ? std::uint16_t{0} : static_cast<std::uint16_t>(static_cast<std::uint32_t>(exponent) << 10 | (bits >> 13 & 0x3ff));
		}

		std::uint8_t ToByte(double linear)
		{
			linear = std::clamp(linear, 0.0, 1.0);
			const double gamma = linear <= 0.0031308 ? linear * 12.92 : 1.055 * std::pow(linear, 1.0 / 2.4) - 0.055;
			return static_cast<std::uint8_t>(gamma * 255.0 + 0.5);
		}

		template <class T>
		void Put(std::vector<std::uint8_t>& out, std::size_t at, T value)
		{
			std::memcpy(out.data() + at, &value, sizeof(value));
		}
	}

	std::optional<SkyColour> AirColour(const Heavens& heavens)
	{
		const Atmosphere* air = nullptr;
		for (const auto& each : heavens.atmospheres)
		{
			if (each.visual && std::isfinite(each.top) && each.top > 0.0 && (!air || each.shape == AirShape::Flat || each.shape == AirShape::Planet))
				air = &each;
		}
		if (!air || heavens.stars.empty())
			return std::nullopt;
		struct Sun
		{
			Vector3d way;
			Vector3d light;
			/// How bright the game draws ground in it
			Vector3d ground;
		};
		auto light = std::make_shared<AirLight>(*air);
		const double height = air->top * 2e-5;
		std::vector<Sun> suns;
		for (const auto& star : heavens.stars)
		{
			auto way = math::Normalized(star.position ? *star.position : star.direction);
			if (way.z < DaySun)
			{
				const double across = std::hypot(way.x, way.y), wide = std::sqrt(1.0 - DaySun * DaySun);
				way = across > 1e-6 ? Vector3d{way.x / across * wide, way.y / across * wide, DaySun} : Vector3d{wide, 0.0, DaySun};
			}
			const auto lit = light->Through(0.0, way.z, star.size) * way.z + light->Sky(0.0, way.z);
			suns.push_back({way, star.light, Times(lit, Ground)});
		}
		return [light, suns, height](const Vector3d& way) {
			const auto along = math::Normalized(way);
			// ground doesn't go through the film, the game's own isn't either
			Vector3d air, ground;
			for (const auto& sun : suns)
			{
				const auto seen = light->Look(height, along.z, math::Dot(along, sun.way), sun.way.z);
				// a surface gives back all of what falls on it in the game, not that over pi
				air += Times(seen.light, sun.light) * std::numbers::pi;
				if (seen.lands)
					ground += Times(Times(seen.through, sun.ground), sun.light);
			}
			return Film(air) + ground;
		};
	}

	std::array<float, 2> PlaceOnSkybox(int side, float x, float y, float z)
	{
		float s = 0.0f, t = 0.0f;
		switch (side)
		{
		case 0: s = -y, t = z; break;
		case 1: s = y, t = z; break;
		case 2: s = x, t = z; break;
		case 3: s = -x, t = z; break;
		case 4: s = -y, t = -x; break;
		default: s = -y, t = x; break;
		}
		return {(s + 1.0f) * 0.5f, 1.0f - (t + 1.0f) * 0.5f};
	}

	SkyColour SkyboxColour(SkyboxSides sides)
	{
		return [sides = std::make_shared<const SkyboxSides>(std::move(sides))](const Vector3d& way) -> Vector3d {
			const Vector3d size{std::abs(way.x), std::abs(way.y), std::abs(way.z)};
			const int axis = size.x >= size.y && size.x >= size.z ? 0 : size.y >= size.z ? 1 : 2;
			const double ahead = way[static_cast<std::size_t>(axis)];
			const int side = axis * 2 + (ahead < 0.0 ? 1 : 0);
			const auto& texture = (*sides)[static_cast<std::size_t>(side)];
			if (!texture || ahead == 0.0)
				return {};
			const auto on = way * (1.0 / std::abs(ahead));
			auto [u, v] = PlaceOnSkybox(side, static_cast<float>(on.x), static_cast<float>(on.y), static_cast<float>(on.z));
			// a side that's half as high has only what's over the horizon, which goes on under it
			v = std::min(v * static_cast<float>(texture->width) / static_cast<float>(texture->height), 0.99f);
			constexpr float Half = 1.0f / 64.0f;
			auto from = [](float at) { return std::clamp(at - Half, 0.0f, 1.0f - 2.0f * Half); };
			const auto colour = MeanColour(*texture, from(u), from(v), from(u) + 2.0f * Half, from(v) + 2.0f * Half);
			return {colour[0], colour[1], colour[2]};
		};
	}

	std::vector<std::uint8_t> CubemapVtf(const SkyColour& colour, int size, bool hdr)
	{
		// each side's mips, the largest first
		std::array<std::vector<std::vector<Vector3d>>, 6> sides;
		Vector3d mean;
		for (int side = 0; side < 6; ++side)
		{
			auto& mips = sides[static_cast<std::size_t>(side)];
			auto& first = mips.emplace_back(static_cast<std::size_t>(size) * static_cast<std::size_t>(size));
			for (int row = 0; row < size; ++row)
			{
				for (int column = 0; column < size; ++column)
				{
					auto& texel = first[static_cast<std::size_t>(row * size + column)];
					texel = colour(WayTo(side, (column + 0.5) / size * 2.0 - 1.0, (row + 0.5) / size * 2.0 - 1.0));
					mean += texel;
				}
			}
			for (int width = size / 2; width > 0; width /= 2)
			{
				const auto& from = mips.back();
				std::vector<Vector3d> to(static_cast<std::size_t>(width) * static_cast<std::size_t>(width));
				for (int row = 0; row < width; ++row)
				{
					for (int column = 0; column < width; ++column)
					{
						const auto at = static_cast<std::size_t>(row * 2 * width * 2 + column * 2), under = at + static_cast<std::size_t>(width * 2);
						to[static_cast<std::size_t>(row * width + column)] = (from[at] + from[at + 1] + from[under] + from[under + 1]) * 0.25;
					}
				}
				mips.push_back(std::move(to));
			}
		}
		mean = mean * (1.0 / (6.0 * size * size));

		const std::size_t texelBytes = hdr ? 8 : 4;
		std::vector<std::uint8_t> out(HeaderSize);
		std::memcpy(out.data(), "VTF\0", 4);
		Put<std::uint32_t>(out, 4, 7);
		Put<std::uint32_t>(out, 8, 4);
		Put<std::uint32_t>(out, 12, HeaderSize);
		Put<std::uint16_t>(out, 16, static_cast<std::uint16_t>(size));
		Put<std::uint16_t>(out, 18, static_cast<std::uint16_t>(size));
		Put<std::uint32_t>(out, 20, EnvMap | ClampS | ClampT | NoLod);
		Put<std::uint16_t>(out, 24, 1);
		for (std::size_t k = 0; k < 3; ++k)
			Put<float>(out, 32 + k * 4, static_cast<float>(mean[k]));
		Put<float>(out, 48, 1.0f);
		Put<std::int32_t>(out, 52, hdr ? Rgba16161616F : Bgra8888);
		out[56] = static_cast<std::uint8_t>(sides[0].size());
		// no small picture
		Put<std::int32_t>(out, 57, -1);
		Put<std::uint16_t>(out, 63, 1);
		// one resource, the picture
		Put<std::uint32_t>(out, 68, 1);
		out[80] = 0x30;
		Put<std::uint32_t>(out, 84, HeaderSize);
		// the smallest mip first
		for (std::size_t mip = sides[0].size(); mip-- > 0;)
		{
			for (int face = 0; face < Faces; ++face)
			{
				const auto texels = sides[0][mip].size();
				const auto at = out.size();
				out.resize(at + texels * texelBytes);
				if (face == 6)
					continue;
				for (std::size_t i = 0; i < texels; ++i)
				{
					const auto& texel = sides[static_cast<std::size_t>(face)][mip][i];
					const auto to = at + i * texelBytes;
					if (hdr)
					{
						for (std::size_t k = 0; k < 3; ++k)
							Put<std::uint16_t>(out, to + k * 2, ToHalf(texel[k]));
						Put<std::uint16_t>(out, to + 6, ToHalf(1.0));
					}
					else
					{
						for (std::size_t k = 0; k < 3; ++k)
							out[to + k] = ToByte(texel[2 - k]);
						out[to + 3] = 255;
					}
				}
			}
		}
		return out;
	}
}
