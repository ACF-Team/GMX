#include "gmx/vphysics/buoyancy_patch.h"

#include "gmx/engine/double_queries.h"
#include "gmx/hooking/detour.h"
#include "gmx/memory/code.h"
#include "gmx/vphysics/buoyancy_sites.h"
#include "gmx/vphysics/client_world.h"
#include "gmx/vphysics/ivp.h"
#include "gmx/vphysics/ivp_sites.h"
#include "gmx/vphysics/liquid_fluids.h"

#include <optional>
#include <span>
#include <utility>

namespace gmx::vphysics
{
	namespace
	{
		constexpr std::size_t SimulateReach = 0x800;

		using SimulateFn = void (*)(std::byte* controller, void* event, void* cores);
		using ObjectMatrixFn = void (*)(void* object, IvpMatrix* matrix);

		struct State
		{
			std::optional<Detour> simulateDetour;
			std::optional<Detour> matrixDetour;
			SimulateFn original = nullptr;
			ObjectMatrixFn originalMatrix = nullptr;
			std::uintptr_t simulate = 0;
			// from sites::
			std::ptrdiff_t core = 0;
			std::ptrdiff_t environment = 0;
			std::ptrdiff_t position = 0;
		};

		State& Current()
		{
			static State state;
			return state;
		}

		/// What the controller running on this thread works relative to
		thread_local const double* shift = nullptr;

		void SimulateHook(std::byte* controller, void* event, void* cores)
		{
			const auto& state = Current();
			struct Running
			{
				explicit Running(std::byte* its) { buoyancyController = its; }
				~Running() { buoyancyController = nullptr; }
			} running(controller);
			auto* core = ReadAt<const std::byte*>(reinterpret_cast<std::uintptr_t>(controller + state.core));
			auto* position = core ? reinterpret_cast<const double*>(core + state.position) : nullptr;
			if (!position || !IsFarIvp(position) || IsClientEnvironment(ReadAt<const void*>(reinterpret_cast<std::uintptr_t>(core + state.environment))))
				return state.original(controller, event, cores);

			const double origin[3] = {position[0], position[1], position[2]};
			// the water's plane comes out of its object's matrix, relative in a query frame
			engine::QueryFrame frame(ToHlPosition({origin[0], origin[1], origin[2]}));
			shift = origin;
			state.original(controller, event, cores);
			shift = nullptr;
		}

		void ObjectMatrixHook(void* object, IvpMatrix* matrix)
		{
			const auto& state = Current();
			state.originalMatrix(object, matrix);
			if (!shift || reinterpret_cast<std::uintptr_t>(GMX_CALLER()) - state.simulate >= SimulateReach)
				return;
			matrix->origin.x -= shift[0];
			matrix->origin.y -= shift[1];
			matrix->origin.z -= shift[2];
		}
	}

	std::expected<BuoyancySites, std::string> BuoyancySites::Locate(const ModuleImage& image)
	{
		auto simulate = sites::BuoyancySimulate.Resolve(image);
		if (!simulate)
			return std::unexpected(simulate.error());
		auto call = sites::BuoyancyObjectMatrix.ResolveIn({reinterpret_cast<const std::byte*>(simulate->Address()), SimulateReach});
		if (!call)
			return std::unexpected(call.error());
		auto objectMatrix = call->Capture<std::uintptr_t>("objectMatrix");
		if (!objectMatrix)
			return std::unexpected(objectMatrix.error());
		return BuoyancySites{.simulate = simulate->Address(), .objectMatrix = *objectMatrix};
	}

	std::expected<void, std::string> BuoyancyPatch::Apply(const ModuleImage& image)
	{
		auto found = BuoyancySites::Locate(image);
		if (!found)
			return std::unexpected(found.error());
		auto& state = Current();
		for (auto [offset, value] : {std::pair{&state.core, &sites::BuoyancyCore}, std::pair{&state.environment, &sites::IvpCoreEnvironment},
				 std::pair{&state.position, &sites::IvpCorePosition}})
		{
			auto got = value->Get();
			if (!got)
				return std::unexpected(got.error());
			*offset = *got;
		}
		auto simulate = Detour::Create(reinterpret_cast<void*>(found->simulate), reinterpret_cast<void*>(&SimulateHook));
		if (!simulate)
			return std::unexpected(simulate.error());
		auto matrix = Detour::Create(reinterpret_cast<void*>(found->objectMatrix), reinterpret_cast<void*>(&ObjectMatrixHook));
		if (!matrix)
			return std::unexpected(matrix.error());
		state.simulate = found->simulate;
		state.original = simulate->Original<SimulateFn>();
		state.originalMatrix = matrix->Original<ObjectMatrixFn>();
		if (auto enabled = matrix->Enable(); !enabled)
			return enabled;
		state.matrixDetour.emplace(std::move(*matrix));
		if (auto enabled = simulate->Enable(); !enabled)
			return enabled;
		state.simulateDetour.emplace(std::move(*simulate));
		return {};
	}
}
