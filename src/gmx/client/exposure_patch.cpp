#include "gmx/client/exposure_patch.h"

#include "gmx/client/exposure.h"
#include "gmx/client/exposure_sites.h"
#include "gmx/client/render_space_sites.h"
#include "gmx/hooking/detour.h"
#include "gmx/level/level.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <optional>
#include <utility>

namespace gmx::client
{
	namespace
	{
		using SetGoalFn = void (*)(void* context, float goal);
		using GetScaleFn = void (*)(void* context, std::array<float, 3>* scale);

		struct State
		{
			std::optional<Detour> detour;
			SetGoalFn original = nullptr;
			int getScaleSlot = 0;
			ExposureHold hold;
			std::chrono::steady_clock::time_point last;
		};

		State& Current()
		{
			static State state;
			return state;
		}

		void SetGoalHook(void* context, float goal)
		{
			auto& state = Current();
			if (std::isfinite(goal) && level::CurrentLevel())
			{
				std::array<float, 3> now{1.0f, 1.0f, 1.0f};
				(*static_cast<GetScaleFn**>(context))[state.getScaleSlot](context, &now);
				goal = state.hold.Goal(goal, now[0]);
			}
			state.original(context, goal);
		}
	}

	void ExposureView(const std::array<float, 3>& angles, float fov)
	{
		auto& state = Current();
		const auto now = std::chrono::steady_clock::now();
		const float seconds = std::chrono::duration<float>(now - std::exchange(state.last, now)).count();
		state.hold.View(angles, fov, std::min(seconds, 0.25f));
	}

	std::expected<void, std::string> ExposurePatch::Apply(const ModuleImage& image)
	{
		auto& state = Current();
		const auto slot = sites::GetToneMappingScaleLinearSlot.Get();
		if (!slot)
			return std::unexpected(slot.error());
		auto function = sites::SetGoalToneMappingScale.Resolve(image);
		if (!function)
			return std::unexpected(function.error());
		auto detour = Detour::Create(reinterpret_cast<void*>(function->Address()), reinterpret_cast<void*>(&SetGoalHook));
		if (!detour)
			return std::unexpected(detour.error());
		state.getScaleSlot = *slot;
		state.original = detour->Original<SetGoalFn>();
		if (auto enabled = detour->Enable(); !enabled)
			return enabled;
		state.detour = std::move(*detour);
		return {};
	}
}
