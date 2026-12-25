#pragma once

#include "gmx/patching/site.h"

// engine.dll's sites for the touch patch (touch_patch.h)

namespace gmx::server::sites
{
	/// Moves its arguments along and jumps to SV_SolidMoved (0x180178150 in 2026.09.17)
	inline constexpr Site SolidMoved = Site("CVEngineServer::SolidMoved")
		.InVTable("CVEngineServer")
		.WithSlot(Windows64, 74)
		.WithSignature(Windows64, "49 8B C1 4D 8B D0 44 0F B6 4C 24 28 48 8B CA 4C 8B C0 49 8B D2 E9")
		.WithSlot(LinuxDev64, 74)
		.WithSignature(LinuxDev64, "48 89 F7 48 89 D6 48 89 CA 41 0F B6 C8 E9");

	/// ...and to SV_TriggerMoved (0x180178170)
	inline constexpr Site TriggerMoved = Site("CVEngineServer::TriggerMoved")
		.InVTable("CVEngineServer")
		.WithSlot(Windows64, 75)
		.WithSignature(Windows64, "48 8B CA 41 0F B6 D0 E9")
		.WithSlot(LinuxDev64, 75)
		.WithSignature(LinuxDev64, "48 89 F7 0F B6 F2 E9");

	/// edict_t::m_pUnk, the entity as an IServerUnknown
	inline constexpr Value<std::ptrdiff_t> EdictUnknown = Value<std::ptrdiff_t>("edict_t::m_pUnk").With(Windows64, 0x10).With(LinuxDev64, 0x10);
}
