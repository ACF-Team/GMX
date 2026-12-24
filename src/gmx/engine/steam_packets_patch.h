#pragma once

#include "gmx/patching/patch.h"

#include <string_view>

// The GMX handshake (handshake_patch.h) for players who join over Steam. Those packets never reach sendto and recvfrom:
// the engine hands them to ISteamNetworking. It's given one of ours that passes them on

namespace gmx::engine
{
	class SteamPacketsPatch final : public Patch
	{
	public:
		std::string_view Name() const override { return "engine gmx handshake over Steam"; }
		std::string_view Module() const override { return "engine.dll"; }
		std::expected<void, std::string> Apply(const ModuleImage& image) override;
	};
}
