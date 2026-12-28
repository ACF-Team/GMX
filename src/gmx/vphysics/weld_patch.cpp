#include "gmx/vphysics/weld_patch.h"

#include "gmx/hooking/detour.h"
#if !defined(_WIN32)
#include "gmx/hooking/linux/keep_registers.h"
#endif
#include "gmx/vphysics/weld_math.h"
#include "gmx/vphysics/weld_sites.h"

#include <algorithm>
#include <optional>
#include <utility>
#include <vector>

namespace gmx::vphysics
{
	namespace
	{
		using StepFn = void (*)(void* constraint, void* step, std::byte* work, float strength, float damping);
		using MassMatrixFn = void (*)(std::byte* core, weld::Rows* rows, weld::Matrix* matrix, float* speeds);

		struct State
		{
			std::vector<Detour> detours;
			StepFn step = nullptr;
			MassMatrixFn massMatrix = nullptr;
		};

		std::optional<State>& Installed()
		{
			static std::optional<State> state;
			return state;
		}

		/// What's in Installed. The hooks run too often to go through its static
		State* active = nullptr;

		void StepHook(void* constraint, void* step, std::byte* work, float strength, float damping)
		{
			if (!weld::Step(static_cast<const std::byte*>(constraint), work, strength, damping))
				active->step(constraint, step, work, strength, damping);
		}

		void MassMatrixHook(std::byte* core, weld::Rows* rows, weld::Matrix* matrix, float* speeds)
		{
			if (!weld::AddToMassMatrix(core, *rows, *matrix, speeds))
				active->massMatrix(core, rows, matrix, speeds);
		}

#if defined(_WIN32)
		/// Only for 5 and 6 rows of 8
		void InvertHook(float* matrix, int stride, int size, float* inverse)
		{
			weld::Invert(matrix, stride, size, inverse);
		}
#else
		/// The matrix is behind the struct, 8 floats a row, and the inverse goes in its place
		int InvertHook(weld::Matrix* matrix, float)
		{
			constexpr int Size = 6, Stride = 8, Values = 0x20;
			auto* values = reinterpret_cast<float*>(reinterpret_cast<std::byte*>(matrix) + Values);
			float inverse[Size * Stride];
			weld::Invert(values, Stride, Size, inverse);
			for (int row = 0; row < Size; ++row)
				std::copy_n(inverse + row * Stride, Size, values + row * Stride);
			return 0;
		}
#endif

		/// What goes in place of the DLL's function
		template <auto Hook>
		void* Replacement()
		{
#if defined(_WIN32)
			return reinterpret_cast<void*>(Hook);
#else
			return reinterpret_cast<void*>(&KeepRegisters<Hook>);
#endif
		}
	}

	std::expected<WeldSites, std::string> WeldSites::Locate(const ModuleImage& image)
	{
		WeldSites found;
		std::uintptr_t checked = 0;
		for (auto [site, address] : {
				 std::pair{&sites::WeldStep, &found.step},
				 {&sites::WeldMassMatrix, &found.massMatrix},
				 {&sites::WeldInvert, &found.invert},
				 {&sites::WeldMultiply, &checked},
				 {&sites::WeldPush, &checked},
#if defined(_WIN32)
				 {&sites::WeldSpeeds, &checked},
#endif
			 })
		{
			auto at = site->Resolve(image);
			if (!at)
				return std::unexpected(at.error());
			*address = at->Address();
		}
		return found;
	}

	std::expected<void, std::string> WeldPatch::Apply(const ModuleImage& image)
	{
		auto found = WeldSites::Locate(image);
		if (!found)
			return std::unexpected(found.error());
		auto& state = Installed();
		state.emplace();
		auto hook = [&](std::uintptr_t target, void* replacement) -> std::expected<void, std::string> {
			auto detour = Detour::Create(reinterpret_cast<void*>(target), replacement);
			if (!detour)
				return std::unexpected(detour.error());
			state->detours.push_back(std::move(*detour));
			return {};
		};
		for (auto hooked : {
				 // only called through the constraint's vtable
				 hook(found->step, reinterpret_cast<void*>(&StepHook)),
				 hook(found->massMatrix, Replacement<&MassMatrixHook>()),
				 hook(found->invert, Replacement<&InvertHook>()),
			 })
		{
			if (!hooked)
			{
				state.reset();
				return hooked;
			}
		}
		state->step = state->detours[0].Original<StepFn>();
		state->massMatrix = state->detours[1].Original<MassMatrixFn>();
		active = &*state;
		for (auto& detour : state->detours)
		{
			if (auto enabled = detour.Enable(); !enabled)
			{
				Remove();
				return enabled;
			}
		}
		return {};
	}

	void WeldPatch::Remove()
	{
		Installed().reset();
		active = nullptr;
	}
}
