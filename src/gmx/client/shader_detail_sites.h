#pragma once

#include "gmx/patching/site.h"

#include <cstddef>

// materialsystem.dll's sites for its video settings (shader_detail_patch.h)

namespace gmx::client::sites
{
	/// CMaterialSystem::ReadConfigFromConVars(MaterialSystem_Config_t*) (materialsystem.dll 0x180020ab0 in 2026.12.03)
	inline constexpr Site ReadConfigFromConVars = Site("CMaterialSystem::ReadConfigFromConVars")
		.WithSignature(Windows64, "40 53 48 83 EC 20 48 83 3D ?? ?? ?? ?? 00 48 8B DA 0F 84 ?? ?? ?? ?? 48 8B 05 ?? ?? ?? ?? 48 8B 50 78 48 8D 48 78 48 85 D2 74 16");
	/// OverrideConfig(const MaterialSystem_Config_t&, bool force), which puts settings in use
	inline constexpr Site OverrideConfig = Site("CMaterialSystem::OverrideConfig")
		.InVTable("CMaterialSystem")
		.WithSlot(Windows64, 16);
	inline constexpr Value<std::ptrdiff_t> ConfigFlags = Value<std::ptrdiff_t>("MaterialSystem_Config_t::m_Flags").With(Windows64, 0x34);
}
