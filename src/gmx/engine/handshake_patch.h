#pragma once

#include "gmx/network_version.h"
#include "gmx/patching/patch.h"

#include <cstdint>
#include <functional>
#include <string_view>
#include <vector>

// How a GMX client and a GMX server find each other, on top of the engine's own connect.
// - A GMX client sends a probe (a connectionless '~' packet with GMX's tag) along with its challenge request and its
//   connect. Stock servers ignore it.
// - A GMX server remembers who probed lately, and tags its S2C_CONNECTION to them. A stock client never probes, so it
//   never sees a tag.
// - The client takes the tag off and knows the server runs GMX, and its network version. No tag: a stock server.
// Each tag carries its side's network version (network_version.h). A GMX server turns away a client whose network
// version isn't its own, always, saying which side is older. It turns clients that didn't probe away too, unless started
// with -gmx_allow_stock. The rejection carries GMX's tag: a GMX client whose probes were lost on the way lets the engine
// connect again (with a probe) instead of showing it.
// It's the same over Steam (connect p2p:<steamid>, steam_packets_patch.h), with Steam IDs for addresses. A server that
// hosts over Steam without saying it's GMX is still known by its map.
// GMod drops a C2S_CONNECT with anything after its Steam ticket, so the connect itself is left as it is.
// The game hosting a level (singleplayer, listen) is its own server: its client is on loopback, which skips all this,
// and remote players joining it go through the server side while the level is GMX

namespace gmx::engine
{
	inline constexpr std::string_view AllowStockOption = "-gmx_allow_stock";

	enum class ServerKind
	{
		/// Not connected to a remote server: the main menu, singleplayer, or our own listen server
		Local,
		/// Asked a server for a challenge, its answer isn't in yet
		Checking,
		Gmx,
		Stock,
	};

	/// Why the last GMX server we tried turned us away
	enum class Rejection
	{
		None,
		/// It has a newer network version than ours
		ServerNewer,
		ServerOlder,
		/// It runs GMX, and the game doesn't draw on Vulkan
		NoVulkan,
	};

	struct ServerConnection
	{
		ServerKind kind = ServerKind::Local;
		/// The server's network version, for a GMX server
		std::uint32_t network = 0;
		/// Since the last connect
		Rejection rejection = Rejection::None;
	};

	/// Client side: what the server we're connecting or connected to is
	ServerConnection CurrentServer();

	/// The game's own server won't host a GMX level: the game doesn't draw on Vulkan
	void TurnedAwayNoVulkan();

	/// Client side: the network version of a GMX server that turned us away for being older than it, once, then 0
	std::uint32_t TakeNewerServerNetwork();

	/// The game starts a level of its own, GMX or not: it's the server its client is on
	void HostLevel(bool gmx);

	/// Client side: the level that's loading has a GMX map
	void GmxLevelLoaded();

	/// Who a packet goes to or comes from
	struct Peer
	{
		/// Of its socket address, or its Steam ID
		std::uint64_t key = 0;
		bool steam = false;
		/// For packets of our own
		std::function<void(const char* packet, int size)> send;
	};

	/// Before the engine's own packet goes out. True when tagged is to go out in its place
	bool Sending(const Peer& to, const char* packet, int size, std::vector<char>& tagged);
	/// How much of a packet that came in is the engine's, 0 for none of it
	int Received(const Peer& from, char* packet, int size);

	class HandshakePatch final : public Patch
	{
	public:
		std::string_view Name() const override { return "engine gmx handshake"; }
		std::string_view Module() const override { return "engine.dll"; }
		std::expected<void, std::string> Apply(const ModuleImage& image) override;
	};
}
