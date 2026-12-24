#include "gmx/client/sky_texture.h"

#include "gmx/client/draw_host.h"
#include "gmx/client/game_files.h"
#include "gmx/client/render_thread.h"
#include "gmx/log.h"
#include "gmx/world/vtf.h"
#include "shaderapi/gmx_shaderapi.h"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <future>
#include <numbers>
#include <optional>

namespace gmx::client
{
	namespace
	{
		constexpr int LargestSide = 1024;

		/// For what's between -1 and 1. What's too small is 0
		std::uint16_t ToHalf(float value)
		{
			const auto bits = std::bit_cast<std::uint32_t>(value);
			const int exponent = static_cast<int>(bits >> 23 & 255) - 112;
			return exponent <= 0 ? std::uint16_t{0} : static_cast<std::uint16_t>((bits >> 16 & 0x8000) | static_cast<std::uint32_t>(exponent) << 10 | (bits >> 13 & 0x3ff));
		}

		using Side = std::optional<world::Texture>;
		using Sides = std::array<Side, 6>;

		struct Made
		{
			std::vector<std::uint16_t> texels;
			int size = 0;
		};

		struct State
		{
			std::string name;
			std::future<Made> making;
			int resets = 0;
		};

		State& Current()
		{
			static State state;
			return state;
		}

		/// east, west, north, south, up and down, as sky.frag's Stars counts them
		constexpr std::array Suffixes{"rt", "lf", "bk", "ft", "up", "dn"};

		/// Where a way is on its side, 0 to 1 from the picture's upper left, as the engine's MakeSkyVec lays them out
		std::array<float, 2> PlaceOn(int side, float x, float y, float z)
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

		Made Make(const Sides& sides)
		{
			Made made;
			for (const auto& side : sides)
				made.size = std::max(made.size, side ? std::min(side->width, LargestSide) : 64);
			made.texels.assign(static_cast<std::size_t>(made.size) * static_cast<std::size_t>(made.size) * 6 * 4, 0);
			std::array<std::future<void>, 6> work;
			for (int side = 0; side < 6; ++side)
			{
				work[static_cast<std::size_t>(side)] = std::async(std::launch::async, [&made, &sides, side] {
					const auto& texture = sides[static_cast<std::size_t>(side)];
					auto* out = made.texels.data() + static_cast<std::size_t>(side) * static_cast<std::size_t>(made.size) * static_cast<std::size_t>(made.size) * 4;
					const float half = 0.5f / static_cast<float>(made.size);
					for (int row = 0; row < made.size; ++row)
					{
						for (int column = 0; column < made.size; ++column, out += 4)
						{
							// no stars of ours on it
							out[3] = ToHalf(-1.0f);
							if (!texture)
								continue;
							auto across = [&](int at) {
								return std::tan(((static_cast<float>(at) + 0.5f) / static_cast<float>(made.size) * 2.0f - 1.0f) * std::numbers::pi_v<float> * 0.25f);
							};
							const int axis = side / 2;
							std::array<float, 3> way{};
							way[static_cast<std::size_t>(axis)] = side % 2 ? -1.0f : 1.0f;
							way[static_cast<std::size_t>((axis + 1) % 3)] = across(column);
							way[static_cast<std::size_t>((axis + 2) % 3)] = across(row);
							auto [u, v] = PlaceOn(side, way[0], way[1], way[2]);
							// a side that's half as high has only what's over the horizon
							v *= static_cast<float>(texture->width) / static_cast<float>(texture->height);
							if (v > 1.0f)
								continue;
							auto from = [half](float at) { return std::clamp(at - half, 0.0f, 1.0f - 2.0f * half); };
							const auto colour = world::MeanColour(*texture, from(u), from(v), from(u) + 2.0f * half, from(v) + 2.0f * half);
							for (std::size_t k = 0; k < 3; ++k)
								out[k] = ToHalf(colour[k]);
						}
					}
				});
			}
			for (auto& each : work)
				each.get();
			return made;
		}
	}

	void UseSkyTexture(const std::string& name)
	{
		auto& state = Current();
		auto* api = HostNow().ShaderApi();
		if (!api)
			return;
		if (const int resets = HostNow().DeviceResets(); resets != state.resets)
		{
			state.resets = resets;
			state.name.clear();
		}
		if (state.making.valid() && state.making.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
		{
			auto made = std::make_shared<Made>(state.making.get());
			if (!state.name.empty() && made->size)
				QueueOnRenderThread([api, made] { api->SetSpace(made->texels.data(), made->size); });
		}
		if (name == state.name || state.making.valid())
			return;
		state.name = name;
		if (name.empty())
		{
			QueueOnRenderThread([api] { api->SetSpace(nullptr, 0); });
			return;
		}
		Sides sides;
		bool any = false;
		for (std::size_t i = 0; i < sides.size(); ++i)
		{
			const auto vmt = LoadVmt("materials/skybox/" + Normalized(name) + Suffixes[i] + ".vmt");
			const auto base = vmt ? vmt->Get("$basetexture") : std::nullopt;
			if (!base)
				continue;
			const auto vtf = ReadGameFile("materials/" + Normalized(*base) + ".vtf");
			auto texture = vtf ? world::ParseVtf(*vtf) : std::unexpected(std::string("not found"));
			if (texture)
			{
				sides[i] = std::move(*texture);
				any = true;
			}
			else
				Log::Warning("gmx_space: {}: {}", *base, texture.error());
		}
		if (!any)
		{
			Log::Warning("gmx_space: no skybox {}", name);
			QueueOnRenderThread([api] { api->SetSpace(nullptr, 0); });
			return;
		}
		state.making = std::async(std::launch::async, [sides = std::move(sides)] { return Make(sides); });
	}
}
