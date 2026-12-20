#include "gmx/platform/shader_api_patch.h"

#include "gmx/hooking/detour.h"
#include "gmx/log.h"
#include "gmx/platform/background_window.h"
#include "gmx/platform/d3d9_device_patch.h"
#include "gmx/platform/process.h"
#include "shaderapi/gmx_shaderapi.h"

#include <array>
#include <atomic>
#include <cctype>
#include <format>
#include <intrin.h>
#include <mutex>
#include <optional>
#include <windows.h>

namespace gmx::platform
{
	namespace
	{
		constexpr std::string_view StockName = "shaderapidx9.dll";
		constexpr const char* OurName = "gmx_shaderapi.dll";

		using LoadLibraryExAFn = HMODULE(WINAPI*)(LPCSTR, HANDLE, DWORD);
		using CreateInterfaceFn = void* (*)(const char* name, int* code);

		struct State
		{
			std::optional<Detour> detour;
			LoadLibraryExAFn original = nullptr;
			std::uintptr_t begin = 0;
			std::uintptr_t end = 0;
			std::atomic<bool> known = false;
			std::atomic<bool> vulkan = false;
			std::atomic<IGmxShaderApi*> api = nullptr;
			std::mutex mutex;
			std::string reason;
		};

		State& Current()
		{
			static State state;
			return state;
		}

		bool EndsWith(std::string_view path, std::string_view name)
		{
			if (path.size() < name.size())
				return false;
			auto tail = path.substr(path.size() - name.size());
			for (std::size_t i = 0; i < name.size(); ++i)
			{
				if (std::tolower(static_cast<unsigned char>(tail[i])) != name[i])
					return false;
			}
			return path.size() == name.size() || tail.data()[-1] == '\\' || tail.data()[-1] == '/';
		}

		void Decide(bool vulkan, std::string reason)
		{
			auto& state = Current();
			{
				std::scoped_lock lock(state.mutex);
				state.reason = std::move(reason);
			}
			state.vulkan = vulkan;
			state.known = true;
		}

		/// gmx_shaderapi, loaded, if it can draw here. Null otherwise, with why
		HMODULE LoadOurs(LoadLibraryExAFn load, std::string& why, IGmxShaderApi*& api)
		{
			auto path = ThisModulePath().replace_filename(OurName).string();
			auto* module = load(path.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
			if (!module)
			{
				why = std::format("{} didn't load (error {}), the Vulkan runtime may be missing", OurName, GetLastError());
				return nullptr;
			}
			auto create = reinterpret_cast<CreateInterfaceFn>(GetProcAddress(module, "CreateInterface"));
			api = create ? static_cast<IGmxShaderApi*>(create(GMX_SHADERAPI_INTERFACE_VERSION, nullptr)) : nullptr;
			if (!api)
			{
				why = std::format("{} has no {}", OurName, GMX_SHADERAPI_INTERFACE_VERSION);
				FreeLibrary(module);
				return nullptr;
			}
			std::array<char, 256> reason{};
			if (!api->VulkanUsable(reason.data(), static_cast<int>(reason.size())))
			{
				why = reason.data();
				FreeLibrary(module);
				return nullptr;
			}
			return module;
		}

		HMODULE WINAPI LoadLibraryExAHook(LPCSTR name, HANDLE file, DWORD flags)
		{
			auto& state = Current();
			auto caller = reinterpret_cast<std::uintptr_t>(_ReturnAddress());
			if (!name || caller < state.begin || caller >= state.end || !EndsWith(name, StockName))
				return state.original(name, file, flags);

			if (HasLaunchOption(D3D9Option))
			{
				Log::Info("shader api: the game draws with its own {} ({})", StockName, D3D9Option);
				Decide(false, std::format("the game was started with {}", D3D9Option));
				return state.original(name, file, flags);
			}
			std::string why;
			IGmxShaderApi* api = nullptr;
			if (auto* ours = LoadOurs(state.original, why, api))
			{
				Log::Info("shader api: the game draws on Vulkan with {}", OurName);
				state.api = api;
				UseShaderApiDevice(*api, HasLaunchOption(BackgroundOption));
				Decide(true, {});
				return ours;
			}
			Log::Error("shader api: the game draws with its own {}: {}", StockName, why);
			Decide(false, why);
			return state.original(name, file, flags);
		}
	}

	std::expected<void, std::string> ShaderApiPatch::Apply(const ModuleImage& image)
	{
		auto& state = Current();
		state.begin = image.base;
		state.end = image.base + image.image.size();
		auto* target = reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "LoadLibraryExA"));
		if (!target)
			return std::unexpected("kernel32.dll doesn't export LoadLibraryExA");
		auto detour = Detour::Create(target, reinterpret_cast<void*>(&LoadLibraryExAHook));
		if (!detour)
			return std::unexpected(detour.error());
		state.original = detour->Original<LoadLibraryExAFn>();
		if (auto enabled = detour->EnableAlways(); !enabled)
			return enabled;
		state.detour = std::move(*detour);
		return {};
	}

	bool VulkanRenderer()
	{
		return Current().vulkan.load();
	}

	IGmxShaderApi* ShaderApi()
	{
		return Current().api.load();
	}

	std::string NoVulkanReason()
	{
		auto& state = Current();
		if (!state.known)
			return {};
		std::scoped_lock lock(state.mutex);
		return state.reason;
	}
}
