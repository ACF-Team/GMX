#include "gmx/client/game_drawing.h"

#include "gmx/air/heavens_now.h"
#include "gmx/client/air.h"
#include "gmx/client/draw_host.h"
#include "gmx/client/frame_requests.h"
#include "gmx/client/game_drawing_sites.h"
#include "gmx/client/level_renderer.h"
#include "gmx/client/sky_cubemap.h"
#include "gmx/client/sun_shadows_patch.h"
#include "gmx/client/world_effects_patch.h"
#include "gmx/engine/client_view_patch.h"
#include "gmx/engine/double_queries.h"
#include "gmx/engine/game_files.h"
#include "gmx/engine/map_files_patch.h"
#include "gmx/log.h"
#include "gmx/memory/code.h"
#include "gmx/platform/d3d9_device_patch.h"
#include "gmx/platform/module.h"
#include "gmx/platform/shader_api_patch.h"
#include "shaderapi/gmx_shaderapi.h"

#include <algorithm>
#include <cstring>
#include <string>

namespace gmx::client
{
	namespace
	{
		constexpr const char* MaterialSystemVersion = "VMaterialSystem080";
		constexpr const char* HardwareConfigVersion = "MaterialSystemHardwareConfig012";

		void* MaterialSystemInterface(const char* version)
		{
			using CreateInterfaceFn = void* (*)(const char* name, int* code);
			auto module = platform::FindLoadedModule("materialsystem.dll");
			auto create = module ? reinterpret_cast<CreateInterfaceFn>(platform::FindExport(*module, "CreateInterface")) : nullptr;
			return create ? create(version, nullptr) : nullptr;
		}

		/// INetworkStringTableContainer's and INetworkStringTable's: engine.dll 0x180206ea0, 0x1802071d0 and 0x180207240 in 2026.12.03
		constexpr const char* StringTablesVersion = "VEngineClientStringTable001";
		constexpr int FindTableSlot = 3, GetNumStringsSlot = 3, GetStringUserDataSlot = 11;

		/// The engine's own copy of a light style: "lightstyles" is a string table with a style's letters at its number
		std::string EngineLightStyle(unsigned style)
		{
			using CreateInterfaceFn = void* (*)(const char* name, int* code);
			auto slot = [](void* object, int index) { return (*static_cast<void* const* const*>(object))[index]; };
			static void* const tables = [] {
				auto module = platform::FindLoadedModule("engine.dll");
				auto create = module ? reinterpret_cast<CreateInterfaceFn>(platform::FindExport(*module, "CreateInterface")) : nullptr;
				auto* found = create ? create(StringTablesVersion, nullptr) : nullptr;
				if (!found)
					Log::Warning("lights: engine.dll has no {}, all of them are on", StringTablesVersion);
				return found;
			}();
			// it goes with the connection
			void* table = tables ? reinterpret_cast<void* (*)(void*, const char*)>(slot(tables, FindTableSlot))(tables, "lightstyles") : nullptr;
			if (!table || static_cast<int>(style) >= reinterpret_cast<int (*)(void*)>(slot(table, GetNumStringsSlot))(table))
				return "m";
			int length = 0;
			const auto* letters = static_cast<const char*>(reinterpret_cast<const void* (*)(void*, int, int*)>(slot(table, GetStringUserDataSlot))(table, static_cast<int>(style), &length));
			return letters && length > 0 ? std::string(letters, strnlen(letters, static_cast<std::size_t>(length))) : std::string("m");
		}

		/// ConVar::SetValue(int)
		using SetIntValueFn = void (*)(void* convar, int value);

		class GameHost final : public DrawHost
		{
		public:
			std::shared_ptr<const level::Level> Level() override { return level::CurrentLevel(); }
			void* Materials() override { return Kept(materials_, MaterialSystemVersion); }
			void* HardwareConfig() override { return Kept(hardware_, HardwareConfigVersion); }
			IGmxShaderApi* ShaderApi() override { return platform::ShaderApi(); }
			std::optional<std::vector<std::uint8_t>> ReadFile(const std::string& name) override { return engine::ReadGameFile(name); }
			IDirect3DDevice9* Device() override { return static_cast<IDirect3DDevice9*>(platform::GameDevice()); }
			int DeviceResets() override { return platform::DeviceResets(); }
			void WatchTexturesMade(const std::function<void()>& make, const std::function<void(void* texture)>& seen) override
			{
				platform::WatchTexturesMade(make, seen);
			}
			void LogDeviceMemory() override { platform::LogDeviceMemory(); }
			std::optional<double> Time() override { return ClientTime(); }
			std::string LightStyle(unsigned style) override { return EngineLightStyle(style); }
			std::optional<math::Vector3d> EnvSun() override { return EnvSunDirection(); }
			const world::Heavens& Heavens() override { return air::HeavensNow(air::Realm::Client); }
			void LitLevelDrawn() override
			{
				// the engine set it for the unlit stub, a world with light turns it off
				if (setFullbright)
					setFullbright(fullbright, 0);
			}
			std::vector<WorldDecal> TakeDecals() override { return TakeWorldDecals(); }
			std::uint64_t DecalClears() override { return WorldDecalClears(); }
			const std::unordered_map<std::uint16_t, WorldShadow>& Shadows() override { return WorldShadows(); }
			const ShadowInfo* ShadowInfoOf(std::uint16_t handle) override { return client::ShadowInfoOf(handle); }
			bool SetFlashlight(std::uint16_t handle) override { return SetFlashlightRenderState(handle); }
			std::vector<WorldLight> Lights() override { return ActiveWorldLights(); }
			void* SkyCubemap() override { return CurrentSkyCubemap(); }

			/// mat_fullbright and its SetValue(int), as the engine sets it for an unlit level
			void* fullbright = nullptr;
			SetIntValueFn setFullbright = nullptr;

		private:
			static void* Kept(void*& kept, const char* version)
			{
				if (!kept)
					kept = MaterialSystemInterface(version);
				return kept;
			}

			void* materials_ = nullptr;
			void* hardware_ = nullptr;
		};

		/// Where the engine sets mat_fullbright 1 for a map without lighting data: after printing "Level unlit", lea rcx,
		/// mat_fullbright then call ConVar::SetValue(int) (engine.dll 0x1800f05b2 in 2026.12.03). A GMX map's stub is such a
		/// map, though its world can have light
		void FindFullbright(GameHost& host)
		{
			auto engine = platform::FindLoadedModule("engine.dll");
			if (!engine)
				return;
			auto message = sites::LevelUnlitMessage.Get();
			auto reach = sites::FullbrightReach.Get();
			if (!message || !reach)
			{
				Log::Warning("level renderer: {}, mat_fullbright stays as the engine sets it", !message ? message.error() : reach.error());
				return;
			}
			auto image = engine->image;
			auto text = std::search(image.begin(), image.end(), reinterpret_cast<const std::byte*>(message->data()),
				reinterpret_cast<const std::byte*>(message->data() + message->size()));
			if (text == image.end())
			{
				Log::Warning("level renderer: engine.dll has no \"Level unlit\" message, mat_fullbright stays as the engine sets it");
				return;
			}
			auto messageAt = engine->base + static_cast<std::uintptr_t>(text - image.begin());
			auto code = reinterpret_cast<std::uintptr_t>(engine->code.data());
			for (std::size_t i = 0; i + 7 <= engine->code.size(); ++i)
			{
				auto at = code + i;
				// lea rcx, [rip + message]
				if (ReadAt<std::uint8_t>(at) != 0x48 || ReadAt<std::uint8_t>(at + 1) != 0x8D || ReadAt<std::uint8_t>(at + 2) != 0x0D ||
					RelativeTarget(at + 3) != messageAt)
					continue;
				for (std::uintptr_t next = at + 7; next < at + static_cast<std::uintptr_t>(*reach); ++next)
				{
					auto lea = sites::FullbrightConVar.ResolveAt(next);
					if (!lea)
						continue;
					auto convar = lea->Capture<std::uintptr_t>("convar");
					auto call = CallTarget(next + 7);
					if (!convar || !call)
						break;
					host.fullbright = reinterpret_cast<void*>(*convar);
					host.setFullbright = reinterpret_cast<SetIntValueFn>(*call);
					return;
				}
				break;
			}
			Log::Warning("level renderer: mat_fullbright not found after the \"Level unlit\" message, it stays as the engine sets it");
		}

		void Draw(unsigned long flags, const math::Vector3d& view)
		{
			DrawLevel(flags, view, engine::ClientFrame().value_or(math::Vector3d{}), engine::ViewFrustum());
		}
	}

	std::expected<void, std::string> InstallGameDrawing()
	{
		static GameHost host;
		SetDrawHost(host);
		if (auto* api = platform::ShaderApi())
			api->SetHdrMap(&engine::LastOpenedIsLitLive);
		if (auto started = StartLevelRenderer(); !started)
			return started;
		FindFullbright(host);
		engine::OnWorldListsDrawn(&Draw);
		engine::SetSkyDrawer(&DrawAirSky);
		return {};
	}

	void UpdateGameDrawing()
	{
		UpdateLevelRenderer();
		ReadFrameRequests();
	}
}
