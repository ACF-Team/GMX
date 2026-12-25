#include "gmx/client/shader_detail_patch.h"

#include "gmx/client/shader_detail_sites.h"
#include "gmx/hooking/detour.h"
#include "gmx/platform/shader_api_patch.h"

#include <cstdint>
#include <cstring>
#include <optional>

namespace gmx::client
{
	namespace
	{
		/// MATSYS_VIDCFG_FLAGS_REDUCE_FILLRATE
		constexpr std::uint32_t ReduceFillrate = 1u << 11;
		/// MaterialSystem_Config_t's size
		constexpr std::size_t ConfigSize = 0x7c;

		using ReadConfigFn = void (*)(void* self, std::byte* config);
		using OverrideConfigFn = bool (*)(void* self, const std::byte* config, bool force);

		struct State
		{
			std::optional<Detour> readDetour;
			std::optional<Detour> overrideDetour;
			ReadConfigFn read = nullptr;
			OverrideConfigFn override = nullptr;
			std::ptrdiff_t flags = 0;
		};

		State& Current()
		{
			static State state;
			return state;
		}

		void KeepShaderDetail(std::byte* config)
		{
			if (!platform::VulkanRenderer())
				return;
			std::uint32_t flags;
			std::memcpy(&flags, config + Current().flags, sizeof(flags));
			flags &= ~ReduceFillrate;
			std::memcpy(config + Current().flags, &flags, sizeof(flags));
		}

		void ReadConfigHook(void* self, std::byte* config)
		{
			Current().read(self, config);
			KeepShaderDetail(config);
		}

		bool OverrideConfigHook(void* self, const std::byte* config, bool force)
		{
			alignas(16) std::byte kept[ConfigSize];
			std::memcpy(kept, config, sizeof(kept));
			KeepShaderDetail(kept);
			return Current().override(self, kept, force);
		}
	}

	std::expected<void, std::string> ShaderDetailPatch::Apply(const ModuleImage& image)
	{
		auto& state = Current();
		auto flags = sites::ConfigFlags.Get();
		if (!flags)
			return std::unexpected(flags.error());
		state.flags = *flags;
		auto hook = [&]<class Fn>(const Site& site, Fn replacement, Fn& original, std::optional<Detour>& kept) -> std::expected<void, std::string> {
			auto found = site.Resolve(image);
			if (!found)
				return std::unexpected(found.error());
			auto detour = Detour::Create(reinterpret_cast<void*>(found->Address()), reinterpret_cast<void*>(replacement));
			if (!detour)
				return std::unexpected(detour.error());
			original = detour->template Original<Fn>();
			if (auto enabled = detour->Enable(); !enabled)
				return enabled;
			kept = std::move(*detour);
			return {};
		};
		if (auto read = hook(sites::ReadConfigFromConVars, &ReadConfigHook, state.read, state.readDetour); !read)
			return read;
		return hook(sites::OverrideConfig, &OverrideConfigHook, state.override, state.overrideDetour);
	}
}
