#include "gmx/client/far_plane_patch.h"

#include "gmx/client/far_plane_sites.h"
#include "gmx/hooking/detour.h"
#include "gmx/level/level.h"
#include "gmx/platform/shader_api_patch.h"
#include "shaderapi/gmx_shaderapi.h"

#include <optional>
#include <utility>

namespace gmx::client
{
	namespace
	{
		/// What the stock default works out to, in the same float maths: r_mapextents' 16,384 x sqrt(3)
		constexpr float StockFar = 16384.0f * 1.73205080757f;
		constexpr float WorldFar = 1073741824.0f;

		using GetZFn = float (*)(void* self);

		struct State
		{
			std::optional<Detour> detour;
			GetZFn original = nullptr;
		};

		State& Current()
		{
			static State state;
			return state;
		}

		float GetZFarHook(void* self)
		{
			float far = Current().original(self);
			if (far != StockFar)
				return far;
			if (!level::CurrentLevel())
				return far;
			auto* api = platform::ShaderApi();
			const float end = api ? api->ViewDistance() : 0.0f;
			return end > 0.0f ? end : WorldFar;
		}
	}

	std::expected<void, std::string> FarPlanePatch::Apply(const ModuleImage& image)
	{
		auto function = sites::GetZFar.Resolve(image);
		if (!function)
			return std::unexpected(function.error());
		auto detour = Detour::Create(reinterpret_cast<void*>(function->Address()), reinterpret_cast<void*>(&GetZFarHook));
		if (!detour)
			return std::unexpected(detour.error());
		auto& state = Current();
		state.original = detour->Original<GetZFn>();
		if (auto enabled = detour->Enable(); !enabled)
			return enabled;
		state.detour = std::move(*detour);
		return {};
	}
}
