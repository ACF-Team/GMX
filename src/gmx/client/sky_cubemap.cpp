#include "gmx/client/sky_cubemap.h"

#include "gmx/client/draw_host.h"
#include "gmx/client/level_renderer.h"
#include "gmx/client/sky_cubemap_sites.h"
#include "gmx/engine/game_files.h"
#include "gmx/engine/map_files_patch.h"
#include "gmx/hooking/detour.h"
#include "gmx/log.h"
#include "gmx/world/heavens.h"
#include "gmx/world/keyvalue_text.h"
#include "gmx/world/sky_cube.h"
#include "gmx/world/vmt.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>

namespace gmx::client
{
	namespace
	{
		constexpr int Size = 32;
		/// In the file's name: another one for a cubemap made another way
		constexpr int Version = 3;

		using DefaultCubemapFn = void* (*)(void* textures);
		using FindTextureFn = void* (*)(void* materials, const char* name, const char* group, bool complain, int flags);
		using AddRefFn = void (*)(void* texture);
		using IsErrorFn = bool (*)(void* texture);

		struct State
		{
			std::optional<Detour> detour;
			DefaultCubemapFn original = nullptr;
			int findTexture = 0;
			int addRef = 0;
			int isError = 0;

			std::mutex mutex;
			/// The maps one's been made for
			std::set<std::string> made;
			/// The one the texture's of
			std::string map;
			bool hdr = false;
			/// ITexture, null for the engine's
			std::atomic<void*> texture = nullptr;
		};

		State& Current()
		{
			static State state;
			return state;
		}

		template <class Fn>
		Fn Slot(void* object, int slot)
		{
			return reinterpret_cast<Fn>((*static_cast<void***>(object))[slot]);
		}

		void* DefaultCubemapHook(void* textures)
		{
			auto& state = Current();
			auto* texture = state.texture.load();
			return texture ? texture : state.original(textures);
		}

		void Remember(const std::string& map)
		{
			auto& state = Current();
			std::scoped_lock lock(state.mutex);
			state.made.insert(map);
		}

		std::optional<world::Vmt> MaterialAt(const std::string& path, int deep = 0)
		{
			auto bytes = engine::ReadGameFile(path);
			if (!bytes || deep > 4)
				return std::nullopt;
			auto vmt = world::ParseVmt(std::string_view(reinterpret_cast<const char*>(bytes->data()), bytes->size()));
			if (!vmt)
				return std::nullopt;
			if (vmt->shader != "patch" || vmt->include.empty())
				return *vmt;
			auto included = MaterialAt(world::Normalized(vmt->include), deep + 1);
			return included ? std::optional(world::Patched(*included, *vmt)) : std::nullopt;
		}

		std::optional<world::SkyColour> SkyOf(const std::string& entities)
		{
			const auto blocks = world::ParseKeyValueBlocks(entities);
			// at noon, where the time goes on
			if (auto air = world::AirColour(world::MapHeavens(blocks, 0.0, 12.0)))
				return air;
			std::string name;
			for (const auto& entity : blocks)
			{
				if (entity.Get("classname") == "worldspawn")
					name = world::Normalized(std::string(entity.Get("skyname").value_or("")));
			}
			if (name.empty())
				return std::nullopt;
			world::SkyboxSides sides;
			bool any = false;
			for (std::size_t i = 0; i < sides.size(); ++i)
			{
				const auto vmt = MaterialAt("materials/skybox/" + name + world::SkyboxSuffixes[i] + ".vmt");
				const auto base = vmt ? vmt->Get("$basetexture") : std::nullopt;
				const auto vtf = base ? engine::ReadGameFile("materials/" + world::Normalized(std::string(*base)) + ".vtf") : std::nullopt;
				if (auto texture = vtf ? world::ParseVtf(*vtf, 256) : std::unexpected(std::string()))
				{
					sides[i] = std::move(*texture);
					any = true;
				}
			}
			return any ? std::optional(world::SkyboxColour(std::move(sides))) : std::nullopt;
		}

		std::optional<std::string> Make(const std::string& map, const std::string& entities, bool hdr)
		{
			const auto folder = engine::GameCacheFolder();
			if (!folder)
				return std::nullopt;
			std::uint64_t hash = 14695981039346656037ull;
			for (unsigned char c : entities)
				hash = (hash ^ c) * 1099511628211ull;
			const auto path = *folder / std::format("{}_{:016x}_sky{}{}.vtf", map, hash, Version, hdr ? "_hdr" : "");
			std::error_code error;
			if (std::filesystem::exists(path, error))
			{
				Remember(map);
				return path.string();
			}
			const auto started = std::chrono::steady_clock::now();
			const auto sky = SkyOf(entities);
			if (!sky)
				return std::nullopt;
			const auto vtf = world::CubemapVtf(*sky, Size, hdr);
			std::filesystem::create_directories(*folder, error);
			std::ofstream out(path, std::ios::binary | std::ios::trunc);
			out.write(reinterpret_cast<const char*>(vtf.data()), static_cast<std::streamsize>(vtf.size()));
			out.close();
			if (!out)
			{
				Log::Warning("map {}: can't write {}", map, path.string());
				std::filesystem::remove(path, error);
				return std::nullopt;
			}
			Log::Info("map {}: a cubemap of its sky made in {:.0f} ms", map, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count());
			Remember(map);
			return path.string();
		}
	}

	void UseSkyCubemap()
	{
		auto& state = Current();
		if (!state.detour)
			return;
		auto map = engine::LastOpenedGmxMap();
		{
			std::scoped_lock lock(state.mutex);
			if (!state.made.contains(map))
				map.clear();
		}
		const bool hdr = CurrentHdrType() != 0;
		if (map == state.map && hdr == state.hdr)
			return;
		state.map = map;
		state.hdr = hdr;
		void* texture = nullptr;
		if (void* materials = map.empty() ? nullptr : HostNow().Materials())
		{
			texture = Slot<FindTextureFn>(materials, state.findTexture)(materials, ("maps/" + map + "/cubemapdefault" + (hdr ? ".hdr" : "")).c_str(), "CubeMap textures", false, 0);
			if (texture && Slot<IsErrorFn>(texture, state.isError)(texture))
				texture = nullptr;
			// for good: a level that's gone can still be in what's queued to be drawn
			if (texture)
				Slot<AddRefFn>(texture, state.addRef)(texture);
		}
		state.texture = texture;
	}

	void* CurrentSkyCubemap()
	{
		return Current().texture;
	}

	std::expected<void, std::string> SkyCubemapPatch::Apply(const ModuleImage& image)
	{
		auto& state = Current();
		auto findTexture = sites::FindTextureSlot.Get();
		auto addRef = sites::TextureAddRefSlot.Get();
		auto isError = sites::TextureIsErrorSlot.Get();
		if (!findTexture || !addRef || !isError)
			return std::unexpected(!findTexture ? findTexture.error() : !addRef ? addRef.error() : isError.error());
		state.findTexture = *findTexture;
		state.addRef = *addRef;
		state.isError = *isError;
		auto site = sites::DefaultCubemap.Resolve(image);
		if (!site)
			return std::unexpected(site.error());
		auto detour = Detour::Create(reinterpret_cast<void*>(site->Address()), reinterpret_cast<void*>(&DefaultCubemapHook));
		if (!detour)
			return std::unexpected(detour.error());
		state.original = detour->Original<DefaultCubemapFn>();
		if (auto enabled = detour->Enable(); !enabled)
			return enabled;
		state.detour = std::move(*detour);
		engine::SetDefaultCubemapMaker(&Make);
		return {};
	}
}
