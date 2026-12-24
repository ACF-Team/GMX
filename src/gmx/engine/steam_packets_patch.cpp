#include "gmx/engine/steam_packets_patch.h"

#include "gmx/engine/handshake_packet.h"
#include "gmx/engine/handshake_patch.h"
#include "gmx/engine/steam_packets_sites.h"
#include "gmx/hooking/detour.h"

#include <atomic>
#include <cstdint>
#include <optional>
#include <vector>

namespace gmx::engine
{
	namespace
	{
		/// k_EP2PSendReliable. The engine's own aren't sent at all while there's no connection yet
		constexpr int Reliable = 2;

		/// ISteamNetworking's first functions
		struct Functions
		{
			bool (*sendP2PPacket)(void* self, std::uint64_t to, const char* packet, std::uint32_t size, int how, int channel);
			bool (*isP2PPacketAvailable)(void* self, std::uint32_t* size, int channel);
			bool (*readP2PPacket)(void* self, char* packet, std::uint32_t most, std::uint32_t* size, std::uint64_t* from, int channel);
		};

		struct Networking
		{
			const Functions* functions;
		};

		struct State
		{
			std::optional<Detour> detour;
			std::atomic<Networking*> steam = nullptr;
		};

		State& Current()
		{
			static State state;
			return state;
		}

		Peer PeerOf(std::uint64_t id, int channel)
		{
			return {.key = id, .steam = true, .send = [=](const char* packet, int size) {
				auto* steam = Current().steam.load();
				steam->functions->sendP2PPacket(steam, id, packet, static_cast<std::uint32_t>(size), Reliable, channel);
			}};
		}

		bool Send(void*, std::uint64_t to, const char* packet, std::uint32_t size, int how, int channel)
		{
			auto* steam = Current().steam.load();
			std::vector<char> tagged;
			if (handshake::IsConnectionless(packet, static_cast<int>(size)) && Sending(PeerOf(to, channel), packet, static_cast<int>(size), tagged))
				return steam->functions->sendP2PPacket(steam, to, tagged.data(), static_cast<std::uint32_t>(tagged.size()), how, channel);
			return steam->functions->sendP2PPacket(steam, to, packet, size, how, channel);
		}

		bool IsAvailable(void*, std::uint32_t* size, int channel)
		{
			auto* steam = Current().steam.load();
			return steam->functions->isP2PPacketAvailable(steam, size, channel);
		}

		/// The engine goes on to the next one when it gets nothing
		bool Read(void*, char* packet, std::uint32_t most, std::uint32_t* size, std::uint64_t* from, int channel)
		{
			auto* steam = Current().steam.load();
			const bool read = steam->functions->readP2PPacket(steam, packet, most, size, from, channel);
			if (read && *size <= most && handshake::IsConnectionless(packet, static_cast<int>(*size)))
				*size = static_cast<std::uint32_t>(Received(PeerOf(*from, channel), packet, static_cast<int>(*size)));
			return read;
		}

		constexpr Functions OurFunctions{&Send, &IsAvailable, &Read};
		Networking ours{&OurFunctions};

		using GetFn = Networking* (*)();

		Networking* GetHook()
		{
			auto& state = Current();
			auto* steam = state.detour->Original<GetFn>()();
			if (!steam)
				return nullptr;
			state.steam = steam;
			return &ours;
		}
	}

	std::expected<void, std::string> SteamPacketsPatch::Apply(const ModuleImage& image)
	{
		auto get = sites::SteamPackets.Resolve(image);
		if (!get)
			return std::unexpected(get.error());
		auto detour = Detour::Create(reinterpret_cast<void*>(get->Address()), reinterpret_cast<void*>(&GetHook));
		if (!detour)
			return std::unexpected(detour.error());
		auto& state = Current();
		state.detour = std::move(*detour);
		return state.detour->Enable();
	}
}
