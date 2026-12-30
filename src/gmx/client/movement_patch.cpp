#include "gmx/client/movement_patch.h"

#include "gmx/engine/double_queries.h"
#include "gmx/engine/liquid_current.h"
#include "gmx/hooking/detour.h"
#include "gmx/memory/code.h"
#include "gmx/server/movement_patch.h"
#include "gmx/server/movement_sites.h"

#include <optional>
#include <utility>

namespace gmx::client
{
	namespace
	{
		using ProcessMovementFn = void (*)(void* self, std::byte* player, std::byte* move);

		struct State
		{
			std::optional<Detour> detour;
			ProcessMovementFn original = nullptr;
			std::ptrdiff_t moveOrigin = 0;
			engine::PlayerMoveFields fields;
		};

		State& Current()
		{
			static State state;
			return state;
		}

		void ProcessMovementHook(void* self, std::byte* player, std::byte* move)
		{
			const auto& state = Current();
			if (player && move)
			{
				const math::Vector3d feet(ReadAt<math::Vector3f>(reinterpret_cast<std::uintptr_t>(move + state.moveOrigin)));
				engine::CarryPlayer(player, state.fields, feet + engine::ClientFrame().value_or(math::Vector3d{}));
			}
			state.original(self, player, move);
		}
	}

	std::expected<void, std::string> MovementPatch::Apply(const ModuleImage& image)
	{
		auto& state = Current();
		auto processMovement = server::sites::ProcessMovement.Resolve(image);
		if (!processMovement)
			return std::unexpected(processMovement.error());
		auto origin = server::FindMoveOrigin(image);
		if (!origin)
			return std::unexpected(origin.error());
		auto fields = engine::PlayerMoveFields::Locate(image);
		if (!fields)
			return std::unexpected(fields.error());
		auto detour = Detour::Create(reinterpret_cast<void*>(processMovement->Address()), reinterpret_cast<void*>(&ProcessMovementHook));
		if (!detour)
			return std::unexpected(detour.error());
		state.moveOrigin = *origin;
		state.fields = *fields;
		state.original = detour->Original<ProcessMovementFn>();
		if (auto enabled = detour->Enable(); !enabled)
			return enabled;
		state.detour.emplace(std::move(*detour));
		return {};
	}
}
