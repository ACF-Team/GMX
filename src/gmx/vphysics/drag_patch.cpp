#include "gmx/vphysics/drag_patch.h"

#include "gmx/air/heavens_now.h"
#include "gmx/hooking/detour.h"
#include "gmx/math/transform.h"
#include "gmx/memory/code.h"
#include "gmx/vphysics/client_world.h"
#include "gmx/vphysics/drag_sites.h"
#include "gmx/vphysics/ivp.h"
#include "gmx/vphysics/ivp_sites.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <optional>
#include <type_traits>

namespace gmx::vphysics
{
	namespace
	{
		/// IVP_U_Vector<IVP_Core>
		struct Cores
		{
			std::uint16_t room = 0;
			std::uint16_t count = 0;
			std::byte** cores = nullptr;
		};

		using SimulateFn = void (*)(std::byte* controller, void* event, Cores* cores);

		struct State
		{
			std::optional<Detour> detour;
			SimulateFn original = nullptr;
			std::ptrdiff_t density = 0;
			std::ptrdiff_t clientData = 0;
			std::ptrdiff_t objects = 0;
			std::ptrdiff_t matrix = 0;
			std::ptrdiff_t position = 0;
			std::ptrdiff_t speed = 0;
			std::ptrdiff_t spin = 0;
		};

		State& Current()
		{
			static State state;
			return state;
		}

		/// Speeds are three floats on a core
		void Add(std::byte* at, const math::Vector3d& change)
		{
			float speed[3];
			std::memcpy(speed, at, sizeof(speed));
			for (std::size_t i = 0; i < 3; ++i)
				speed[i] = static_cast<float>(speed[i] + change[i]);
			std::memcpy(at, speed, sizeof(speed));
		}

		/// HL's axes to IVP's
		math::Vector3d Turned(const math::Vector3d& hl)
		{
			return {hl.x, -hl.z, hl.y};
		}

		/// From the world to a core's own axes
		math::Vector3d ToCore(const std::byte* matrix, const math::Vector3d& world)
		{
			IvpMatrix core;
			std::memcpy(&core, matrix, sizeof(core));
			math::Vector3d local;
			for (const auto& [row, along] : {std::pair{&core.rows[0], world.x}, std::pair{&core.rows[1], world.y}, std::pair{&core.rows[2], world.z}})
				local += math::Vector3d{row->x, row->y, row->z} * along;
			return local;
		}

		/// The realm whose physics a core is in
		air::Realm RealmOf(const State& state, const std::byte* core)
		{
			auto objects = ReadAt<std::uintptr_t>(reinterpret_cast<std::uintptr_t>(core + state.objects));
			auto object = ReadAt<const void*>(ReadAt<std::uintptr_t>(objects) + state.clientData);
			return IsClientObject(object) ? air::Realm::Client : air::Realm::Server;
		}

		void SimulateHook(std::byte* controller, void* event, Cores* cores)
		{
			auto& state = Current();
			if (cores->count == 0)
				return state.original(controller, event, cores);
			auto realm = RealmOf(state, cores->cores[0]);
			if (!air::ChangesDrag(realm))
				return state.original(controller, event, cores);

			const auto& heavens = air::HeavensNow(realm);
			auto* density = reinterpret_cast<float*>(controller + state.density);
			const float physenv = *density;
			// from the last one, as vphysics goes
			for (int i = cores->count - 1; i >= 0; --i)
			{
				auto* core = cores->cores[i];
				IvpPoint at;
				std::memcpy(&at, core + state.position, sizeof(at));
				auto air = world::AirAt(heavens, ToHlPosition(at), physenv);
				auto velocity = Turned(air.velocity) * MetresPerInch;
				auto spin = Turned(air.spin);
				bool moves = velocity != math::Vector3d{}, turns = spin != math::Vector3d{};
				if (turns)
					spin = ToCore(core + state.matrix, spin);
				if (moves)
					Add(core + state.speed, -velocity);
				if (turns)
					Add(core + state.spin, -spin);
				*density = static_cast<float>(air.density);
				Cores one{.room = 1, .count = 1, .cores = &core};
				state.original(controller, event, &one);
				if (moves)
					Add(core + state.speed, velocity);
				if (turns)
					Add(core + state.spin, spin);
			}
			*density = physenv;
		}
	}

	std::expected<void, std::string> DragPatch::Apply(const ModuleImage& image)
	{
		auto simulate = sites::DragSimulation.Resolve(image);
		if (!simulate)
			return std::unexpected(simulate.error());
		auto& state = Current();
		for (auto [offset, value] : {std::pair{&state.density, &sites::DragAirDensity}, std::pair{&state.clientData, &sites::IvpObjectClientData},
				 std::pair{&state.objects, &sites::IvpCoreObjects}, std::pair{&state.matrix, &sites::IvpCoreMatrix},
				 std::pair{&state.position, &sites::IvpCorePosition}, std::pair{&state.speed, &sites::IvpCoreSpeed},
				 std::pair{&state.spin, &sites::IvpCoreRotationSpeed}})
		{
			auto got = value->Get();
			if (!got)
				return std::unexpected(got.error());
			*offset = *got;
		}
		auto detour = Detour::Create(reinterpret_cast<void*>(simulate->Address()), reinterpret_cast<void*>(&SimulateHook));
		if (!detour)
			return std::unexpected(detour.error());
		state.original = detour->Original<SimulateFn>();
		if (auto enabled = detour->Enable(); !enabled)
			return enabled;
		state.detour.emplace(std::move(*detour));
		return {};
	}
}
