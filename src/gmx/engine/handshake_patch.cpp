#include "gmx/engine/handshake_patch.h"

#include "gmx/activation.h"
#include "gmx/engine/handshake_packet.h"
#include "gmx/engine/handshake_sites.h"
#include "gmx/engine/origin_encoding_patch.h"
#include "gmx/hooking/detour.h"
#include "gmx/log.h"
#include "gmx/platform/process.h"
#if defined(_WIN32)
#include "gmx/platform/shader_api_patch.h"
#endif
#include "gmx/platform/sockets.h"
#include "gmx/version.h"

#include <atomic>
#include <charconv>
#include <chrono>
#include <cstring>
#include <format>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace gmx::engine
{
	namespace
	{
		using namespace handshake;

		const std::string StockMessage = std::format("This server runs GMX (Garry's Mod Extended) and only takes GMX clients.\n"
													 "Install GMX in Garry's Mod to join: https://github.com/{}/releases/latest\n"
													 "If you have, a Garry's Mod update may have removed it: run the GMX installer "
													 "again to repair it.",
			Repository);

		constexpr auto ProbeLifetime = std::chrono::seconds(60);
		constexpr auto RejectInterval = std::chrono::seconds(1);
		/// How many addresses the server keeps at once, probed or turned away: a flood from many can't grow them past it
		constexpr std::size_t MaxTracked = 65536;
		/// How often addresses past their time are let go
		constexpr auto PruneInterval = std::chrono::seconds(1);
		/// A GMX client turned away as if it hadn't probed (its probes were lost) lets the engine send its connect again
		/// this many times before it shows the rejection
		constexpr int RejectRetries = 3;
		/// Test aid: the client drops its first two probes, as a lossy network might, or as many as follow it
		/// (-gmx_test_lose_probes 100 drops every one, so a GMX server turns it away as a stock client)
		constexpr std::string_view LoseProbesOption = "-gmx_test_lose_probes";

		using platform::AddressLength;
		using platform::BufferLength;
		using platform::Socket;
		using platform::SocketResult;
		using Clock = std::chrono::steady_clock;

		/// A client's probe: when, its network version, and what it can do
		struct ProbeRecord
		{
			Clock::time_point when;
			std::uint32_t network = 0;
			std::uint32_t capabilities = 0;
		};

		struct State
		{
			std::vector<Detour> detours;
			platform::SendToFn sendTo = nullptr;
			platform::RecvFromFn recvFrom = nullptr;
			bool allowStock = false;
			/// Where C2S_CONNECT has the client's challenge (handshake_sites.h)
			int clientChallengeOffset = 0;

			std::atomic<ServerKind> kind = ServerKind::Local;
			/// The server was asked over Steam
			std::atomic<bool> steam = false;
			std::atomic<std::uint32_t> network = 0;
			std::atomic<std::uint32_t> newerServerNetwork = 0;
			std::atomic<Rejection> rejection = Rejection::None;
			std::atomic<int> rejectRetries = 0;
			std::atomic<int> probesToLose = 0;

			std::mutex mutex;
			// server: who probed lately, and who was turned away lately
			std::unordered_map<std::uint64_t, ProbeRecord> probed;
			std::unordered_map<std::uint64_t, Clock::time_point> rejected;
			Clock::time_point pruned;
			Clock::time_point turnedAwayLogged;
			int turnedAwaySince = 0;
		};

		State& Current()
		{
			static State state;
			return state;
		}

		Tag OurTag(Reason reason = Reason::None)
		{
			return MakeTag(NetworkVersion, reason);
		}

		std::uint64_t AddressKey(const sockaddr* address)
		{
			if (!address || address->sa_family != AF_INET)
				return 0;
			const auto* in = reinterpret_cast<const sockaddr_in*>(address);
			return (static_cast<std::uint64_t>(in->sin_addr.s_addr) << 16) | in->sin_port;
		}

		std::uint32_t ClientCapabilities()
		{
#if defined(_WIN32)
			return platform::VulkanRenderer() || platform::HasLaunchOption(platform::TestD3D9MapsOption) ? DrawsGmxMaps : 0;
#else
			return 0;
#endif
		}

		void SendProbe(const Peer& to)
		{
			if (Current().probesToLose > 0)
			{
				--Current().probesToLose;
				return;
			}
			char packet[5 + sizeof(Tag)];
			std::memcpy(packet, &Connectionless, 4);
			packet[4] = Probe;
			auto tag = MakeTag(NetworkVersion, Reason::None, ClientCapabilities());
			std::memcpy(packet + 5, &tag, sizeof(tag));
			to.send(packet, sizeof(packet));
		}

		/// Logged once a second at most, with how many more there were: a flood doesn't fill the log
		void NoteTurnedAway(const std::string& who)
		{
			auto& state = Current();
			std::scoped_lock lock(state.mutex);
			auto now = Clock::now();
			if (now - state.turnedAwayLogged < PruneInterval)
			{
				++state.turnedAwaySince;
				return;
			}
			if (state.turnedAwaySince)
				Log::Info("handshake: turned away {}, and {} more since the last", who, state.turnedAwaySince);
			else
				Log::Info("handshake: turned away {}", who);
			state.turnedAwayLogged = now;
			state.turnedAwaySince = 0;
		}

		/// Addresses past their time go, once a second at most. Under the state's lock
		void Prune(State& state, Clock::time_point now)
		{
			if (now - state.pruned < PruneInterval)
				return;
			state.pruned = now;
			std::erase_if(state.probed, [&](const auto& entry) { return now - entry.second.when > ProbeLifetime; });
			std::erase_if(state.rejected, [&](const auto& entry) { return now - entry.second >= RejectInterval; });
		}

		/// What a client probed with lately
		std::optional<ProbeRecord> Probed(const Peer& from)
		{
			auto& state = Current();
			std::scoped_lock lock(state.mutex);
			auto found = state.probed.find(from.key);
			if (found == state.probed.end() || Clock::now() - found->second.when >= ProbeLifetime)
				return std::nullopt;
			return found->second;
		}

		constexpr std::string_view NoVulkanMessage =
			"GMX maps need Vulkan 1.3, and your game draws with Direct3D 9.\nUpdate your graphics driver, and start the game without -gmx_d3d9.";

		std::string MismatchMessage(std::uint32_t client)
		{
			if (client < NetworkVersion)
				return std::format("This server runs a newer GMX (network {}, yours is {}).\nUpdate GMX to join: gmx_update in the "
								   "console, or Update in the main menu.",
					NetworkVersion, client);
			return std::format("This server runs an older GMX (network {}, yours is {}).\nIt needs updating before you can join.",
				NetworkVersion, client);
		}

		void SendReject(const char* connect, int length, const Peer& to, std::string_view message, Reason reason)
		{
			auto& state = Current();
			{
				// rejections mustn't be an amplifier: one a second per address at most
				std::scoped_lock lock(state.mutex);
				auto now = Clock::now();
				Prune(state, now);
				auto found = state.rejected.find(to.key);
				if (found != state.rejected.end() && now - found->second < RejectInterval)
					return;
				if (found == state.rejected.end() && state.rejected.size() >= MaxTracked)
					return;
				state.rejected[to.key] = now;
			}
			auto challenge = ChallengeIn(connect, length, state.clientChallengeOffset);
			// tagged after the message's end, which a stock client never reads, so a GMX client knows it's GMX's
			std::vector<char> packet(9 + message.size() + 1 + sizeof(Tag));
			std::memcpy(packet.data(), &Connectionless, 4);
			packet[4] = Reject;
			std::memcpy(packet.data() + 5, &challenge, 4);
			std::memcpy(packet.data() + 9, message.data(), message.size());
			packet[9 + message.size()] = '\0';
			auto tag = OurTag(reason);
			std::memcpy(packet.data() + 10 + message.size(), &tag, sizeof(tag));
			to.send(packet.data(), static_cast<int>(packet.size()));
		}

		Peer PeerAt(Socket socket, const sockaddr* address, AddressLength addressLength)
		{
			return {.key = AddressKey(address), .send = [=](const char* packet, int size) {
				Current().sendTo(socket, packet, static_cast<BufferLength>(size), 0, address, addressLength);
			}};
		}

		SocketResult GMX_SOCKET_API SendToHook(Socket socket, const char* buffer, BufferLength size, int flags, const sockaddr* to,
			AddressLength toLength)
		{
			auto& state = Current();
			int length = static_cast<int>(size);
			if (!IsConnectionless(buffer, length))
				return state.sendTo(socket, buffer, size, flags, to, toLength);
			std::vector<char> tagged;
			if (!Sending(PeerAt(socket, to, toLength), buffer, length, tagged))
				return state.sendTo(socket, buffer, size, flags, to, toLength);
			auto all = static_cast<BufferLength>(tagged.size());
			auto sent = state.sendTo(socket, tagged.data(), all, flags, to, toLength);
			return sent == static_cast<SocketResult>(all) ? static_cast<SocketResult>(size) : sent;
		}

		SocketResult GMX_SOCKET_API RecvFromHook(Socket socket, char* buffer, BufferLength length, int flags, sockaddr* from,
			AddressLength* fromLength)
		{
			auto received = Current().recvFrom(socket, buffer, length, flags, from, fromLength);
			if (received <= 0 || !IsConnectionless(buffer, static_cast<int>(received)))
				return received;
			int left = Received(PeerAt(socket, from, fromLength ? *fromLength : 0), buffer, static_cast<int>(received));
			// not for the engine: as if nothing had come in
			return left ? static_cast<SocketResult>(left) : platform::NothingReceived();
		}
	}

	bool Sending(const Peer& to, const char* buffer, int length, std::vector<char>& tagged)
	{
		auto& state = Current();
		bool challenge = IsConnectionless(buffer, length, ChallengeRequest);
		if (challenge || IsConnectionless(buffer, length, Connect))
			SendProbe(to);
		if (challenge)
		{
			// off to a remote server: the game's own one has shut down
			if (!platform::IsDedicatedServer() && GmxActive())
				SetGmxActive(false);
			state.rejectRetries = 0;
			state.kind = ServerKind::Checking;
			state.steam = to.steam;
			state.network = 0;
			state.rejection = Rejection::None;
			SetWideOrigins(false);
		}

		// the server's yes, tagged for a client that probed
		if (!GmxActive() || !IsConnectionless(buffer, length, Connection) || !Probed(to))
			return false;
		auto tag = OurTag();
		tagged.assign(buffer, buffer + length);
		tagged.insert(tagged.end(), reinterpret_cast<const char*>(&tag), reinterpret_cast<const char*>(&tag + 1));
		return true;
	}

	int Received(const Peer& from, char* buffer, int got)
	{
		auto& state = Current();
		Tag tag;
		if (IsConnectionless(buffer, got, Probe))
		{
			if (WithoutTag(buffer, got, tag) == 5)
			{
				std::scoped_lock lock(state.mutex);
				auto now = Clock::now();
				Prune(state, now);
				if (state.probed.size() < MaxTracked || state.probed.contains(from.key))
					state.probed[from.key] = {now, tag.network, tag.capabilities};
			}
			return 0;
		}

		if (IsConnectionless(buffer, got, Connect) && GmxActive())
		{
			auto probe = Probed(from);
			if (probe && probe->network != NetworkVersion)
			{
				NoteTurnedAway(std::format("a GMX client of network {}", probe->network));
				SendReject(buffer, got, from, MismatchMessage(probe->network), Reason::Mismatch);
				return 0;
			}
			if (probe && !(probe->capabilities & DrawsGmxMaps))
			{
				NoteTurnedAway("a GMX client that doesn't draw on Vulkan");
				SendReject(buffer, got, from, NoVulkanMessage, Reason::NoVulkan);
				return 0;
			}
			if (!probe && !state.allowStock)
			{
				NoteTurnedAway("a client without GMX");
				SendReject(buffer, got, from, StockMessage, Reason::NotProbed);
				return 0;
			}
		}

		// a GMX server that didn't see this client's probes: the engine sends its connect again, with a probe
		if (IsConnectionless(buffer, got, Reject))
		{
			auto stripped = WithoutTag(buffer, got, tag);
			if (!stripped)
				return got;
			if (tag.reason == Reason::Mismatch)
			{
				Log::Info("handshake: the server's network is {}, ours {}", tag.network, NetworkVersion);
				if (tag.network > NetworkVersion)
					state.newerServerNetwork = tag.network;
				state.network = tag.network;
				state.rejection = tag.network > NetworkVersion ? Rejection::ServerNewer : Rejection::ServerOlder;
				// turned away for good: back to the menu
				state.kind = ServerKind::Local;
				return *stripped;
			}
			if (tag.reason == Reason::NoVulkan)
			{
				Log::Info("handshake: the server runs GMX, and the game doesn't draw on Vulkan");
				state.rejection = Rejection::NoVulkan;
				state.kind = ServerKind::Local;
				return *stripped;
			}
			if (state.rejectRetries++ < RejectRetries)
			{
				Log::Info("handshake: a GMX server didn't see our probe, connecting again");
				return 0;
			}
			return *stripped;
		}

		if (IsConnectionless(buffer, got, Connection))
		{
			auto stripped = WithoutTag(buffer, got, tag);
			state.network = stripped ? tag.network : 0;
			state.kind = stripped ? ServerKind::Gmx : ServerKind::Stock;
			SetWideOrigins(stripped.has_value());
			Log::Info("handshake: the server is {}", stripped ? std::format("GMX (network {})", tag.network) : "stock");
			return stripped ? *stripped : got;
		}
		return got;
	}

	void GmxLevelLoaded()
	{
		auto& state = Current();
		if (!state.steam || state.kind == ServerKind::Local || state.kind == ServerKind::Gmx)
			return;
		state.kind = ServerKind::Gmx;
		SetWideOrigins(true);
		Log::Info("handshake: the server didn't say so over Steam, but its map is GMX's");
	}

	ServerConnection CurrentServer()
	{
		const auto& state = Current();
		return {.kind = state.kind.load(), .network = state.network.load(), .rejection = state.rejection.load()};
	}

	void TurnedAwayNoVulkan()
	{
		auto& state = Current();
		state.kind = ServerKind::Local;
		state.rejection = Rejection::NoVulkan;
	}

	std::uint32_t TakeNewerServerNetwork()
	{
		return Current().newerServerNetwork.exchange(0);
	}

	void HostLevel(bool gmx)
	{
		auto& state = Current();
		state.kind = ServerKind::Local;
		state.steam = false;
		state.network = gmx ? NetworkVersion : 0;
		state.rejection = Rejection::None;
		SetWideOrigins(gmx && !state.allowStock);
	}

	std::expected<void, std::string> HandshakePatch::Apply(const ModuleImage&)
	{
		auto challengeOffset = sites::ClientChallengeOffset.Get();
		if (!challengeOffset)
			return std::unexpected(challengeOffset.error());
		auto& state = Current();
		state.clientChallengeOffset = *challengeOffset;
		state.allowStock = platform::HasLaunchOption(AllowStockOption);
		if (platform::HasLaunchOption(LoseProbesOption))
		{
			int count = 2;
			if (auto value = platform::LaunchOptionValue(LoseProbesOption))
				std::from_chars(value->data(), value->data() + value->size(), count);
			state.probesToLose = count;
		}
		// every client of a server that turns stock away can take doubles
		if (platform::IsDedicatedServer())
			OnGmxSwitch([](bool on) { SetWideOrigins(on && !Current().allowStock); });
		auto hook = [&](const char* name, void* replacement, void** original) -> std::expected<void, std::string> {
			auto* target = platform::SocketFunction(name);
			if (!target)
				return std::unexpected(std::format("no {}", name));
			auto detour = Detour::Create(target, replacement);
			if (!detour)
				return std::unexpected(detour.error());
			*original = detour->Original<void*>();
			if (auto enabled = detour->Enable(); !enabled)
				return enabled;
			state.detours.push_back(std::move(*detour));
			return {};
		};
		if (auto hooked = hook("sendto", reinterpret_cast<void*>(&SendToHook), reinterpret_cast<void**>(&state.sendTo)); !hooked)
			return hooked;
		return hook("recvfrom", reinterpret_cast<void*>(&RecvFromHook), reinterpret_cast<void**>(&state.recvFrom));
	}
}
