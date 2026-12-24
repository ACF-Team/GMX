#pragma once

#include "gmx/patching/site.h"

// engine.dll's site for the handshake over Steam (steam_packets_patch.h)

namespace gmx::engine::sites
{
	/// The ISteamNetworking the engine sends and takes P2P packets with, null without P2P. 0x1801fc1e0 in 2026.12.03.
	/// NET_SendPacket and the engine's receive call it each time, and only use its first three functions
	inline constexpr Site SteamPackets = Site("the engine's ISteamNetworking")
		.WithSignature(Windows64,
			"48 83 EC 28 65 48 8B 04 25 58 00 00 00 8B 0D ?? ?? ?? ?? BA ?? ?? ?? ?? 48 8B 0C C8 8B 04 0A 39 05 ?? ?? ?? ?? 7F ?? "
			"80 3D ?? ?? ?? ?? 00 75 ?? 33 C0 48 83 C4 28 C3 48 8B 05 ?? ?? ?? ?? 48 85 C0 75 ?? 48 8B 0D ?? ?? ?? ?? 48 8B 01 "
			"FF 90 80 00 00 00");
}
