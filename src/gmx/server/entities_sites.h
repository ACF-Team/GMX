#pragma once

#include "gmx/patching/site.h"

// server.dll's sites for the entities patch (entities_patch.h); the rest it uses are in server_binary_sites.h

namespace gmx::server::sites
{
	/// CBaseEntity::SetParent( pParent, iAttachment ) (0x1802e99c0 in 2026.09.17): -1 is the attachment it has
	inline constexpr Site SetParent = Site("CBaseEntity::SetParent")
		.InVTable("CBaseEntity")
		.WithSlot(Windows64, 34)
		.WithSignature(Windows64, "40 55 56 41 54 41 57 48 8D 6C 24 D8 48 81 EC 28 01 00 00 45 8B E0 4C 8B FA 48 8B F1 41 83 F8 FF")
		.WithSlot(LinuxDev64, 35)
		.WithSignature(LinuxDev64, "55 48 89 E5 41 57 41 56 41 89 D6 41 55 41 54 49 89 F4 53 48 89 FB 48 81 EC F8 00 00 00 83 FA FF");

	/// CBaseEntity::VPhysicsGetObjectList: a ragdoll's bones in its m_ragPos order
	inline constexpr Value<int> ObjectListSlot = Value<int>("CBaseEntity::VPhysicsGetObjectList slot").With(Windows64, 169).With(LinuxDev64, 170);
}
