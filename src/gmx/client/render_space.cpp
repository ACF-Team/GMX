#include "gmx/client/render_space.h"

#include "gmx/client/level_renderer_sites.h"
#include "gmx/client/render_space_sites.h"

#include <array>
#include <cstdint>
#include <cstring>
#include <utility>
#include <vector>

namespace gmx::client
{
	namespace
	{
		using Matrix = std::array<float, 16>;
		using GetRenderContextFn = void* (*)(void* materials);
		using RenderContextFn = void (*)(void* context);
		using GetMatrixFn = void (*)(void* context, int mode, Matrix* out);

		/// IMatRenderContext's AddRef and Release, which Lua's bindings call around using it
		constexpr int RenderContextAddRefSlot = 0;
		constexpr int RenderContextReleaseSlot = 1;
		/// MaterialMatrixMode_t's MATERIAL_VIEW, MATERIAL_PROJECTION and MATERIAL_MODEL
		constexpr int MaterialView = 0;
		constexpr int MaterialProjection = 1;
		constexpr int MaterialModel = 10;

		void* const* materials_ = nullptr;
		int getRenderContextSlot_ = 0;
		int getMatrixSlot_ = 0;

		template <class Fn>
		Fn Virtual(void* object, int slot)
		{
			return (*reinterpret_cast<Fn**>(object))[slot];
		}

		/// The render context's fog slots, from render_space_sites.h
		struct FogSlots
		{
			bool known = false;
			int getFogMode = 0;
			int getFogColor = 0;
			int getFogDistances = 0;
			int getToneMappingScaleLinear = 0;
			int fogMaxDensity = 0;
		};

		/// Read once, not known when one isn't
		const FogSlots& KnownSlots()
		{
			static const FogSlots slots = [] {
				FogSlots read;
				read.known = true;
				auto take = [&](int& out, const Value<int>& value) {
					if (auto got = value.Get())
						out = *got;
					else
						read.known = false;
				};
				take(read.getFogMode, sites::GetFogModeSlot);
				take(read.getFogColor, sites::GetFogColorSlot);
				take(read.getFogDistances, sites::GetFogDistancesSlot);
				take(read.getToneMappingScaleLinear, sites::GetToneMappingScaleLinearSlot);
				take(read.fogMaxDensity, sites::FogMaxDensitySlot);
				return read;
			}();
			return slots;
		}

		/// Where a context's FogMaxDensity keeps the density, by the function: null for one that doesn't. Main thread
		std::optional<std::int32_t> MaxDensityAt(std::uintptr_t setter)
		{
			static std::vector<std::pair<std::uintptr_t, std::optional<std::int32_t>>> known;
			for (const auto& [function, at] : known)
			{
				if (function == setter)
					return at;
			}
			std::optional<std::int32_t> at;
			if (auto found = sites::FogMaxDensity.ResolveAt(setter))
			{
				if (auto offset = found->Capture<std::int32_t>("at"))
					at = *offset;
			}
			known.emplace_back(setter, at);
			return at;
		}

		/// The context, held for the call
		template <class Fn>
		auto WithContext(Fn fn) -> std::optional<decltype(fn(static_cast<void*>(nullptr)))>
		{
			if (!materials_)
				return std::nullopt;
			auto* materials = *materials_;
			if (!materials)
				return std::nullopt;
			auto* context = Virtual<GetRenderContextFn>(materials, getRenderContextSlot_)(materials);
			if (!context)
				return std::nullopt;
			Virtual<RenderContextFn>(context, RenderContextAddRefSlot)(context);
			auto out = fn(context);
			Virtual<RenderContextFn>(context, RenderContextReleaseSlot)(context);
			return out;
		}

		struct MatrixSlots
		{
			int matrixMode = 0;
			int pushMatrix = 0;
			int popMatrix = 0;
			int translate = 0;
		};

		const MatrixSlots& KnownMatrixSlots()
		{
			static const MatrixSlots slots{*sites::MatrixModeSlot.Get(), *sites::PushMatrixSlot.Get(), *sites::PopMatrixSlot.Get(), *sites::TranslateSlot.Get()};
			return slots;
		}

		int ModeOf(MatrixStack stack)
		{
			return stack == MatrixStack::View ? MaterialView : MaterialModel;
		}

		bool IsIdentity(const Matrix& m)
		{
			for (int i = 0; i < 16; ++i)
			{
				if (m[i] != (i % 5 == 0 ? 1.0f : 0.0f))
					return false;
			}
			return true;
		}
	}

	std::optional<std::array<float, 16>> CurrentViewProjection()
	{
		if (!materials_)
			return std::nullopt;
		auto* materials = *materials_;
		if (!materials)
			return std::nullopt;
		auto* context = Virtual<GetRenderContextFn>(materials, getRenderContextSlot_)(materials);
		if (!context)
			return std::nullopt;
		Virtual<RenderContextFn>(context, RenderContextAddRefSlot)(context);
		Matrix view{};
		Matrix projection{};
		auto getMatrix = Virtual<GetMatrixFn>(context, getMatrixSlot_);
		getMatrix(context, MaterialView, &view);
		getMatrix(context, MaterialProjection, &projection);
		Virtual<RenderContextFn>(context, RenderContextReleaseSlot)(context);
		Matrix out{};
		for (int r = 0; r < 4; ++r)
			for (int c = 0; c < 4; ++c)
				for (int k = 0; k < 4; ++k)
					out[static_cast<std::size_t>(r * 4 + c)] += projection[static_cast<std::size_t>(r * 4 + k)] * view[static_cast<std::size_t>(k * 4 + c)];
		return out;
	}

	std::optional<std::array<float, 16>> CurrentProjection()
	{
		return WithContext([](void* context) {
			Matrix out{};
			Virtual<GetMatrixFn>(context, getMatrixSlot_)(context, MaterialProjection, &out);
			return out;
		});
	}

	std::optional<std::array<float, 16>> CurrentView()
	{
		return WithContext([](void* context) {
			Matrix out{};
			Virtual<GetMatrixFn>(context, getMatrixSlot_)(context, MaterialView, &out);
			return out;
		});
	}

	std::optional<std::array<float, 3>> CurrentEye()
	{
		auto view = CurrentView();
		if (!view)
			return std::nullopt;
		// the inverse of a rotation then a move: -R^T t
		const auto& m = *view;
		std::array<float, 3> eye{};
		for (int c = 0; c < 3; ++c)
			eye[static_cast<std::size_t>(c)] = -(m[static_cast<std::size_t>(c)] * m[3] + m[static_cast<std::size_t>(4 + c)] * m[7] +
				m[static_cast<std::size_t>(8 + c)] * m[11]);
		return eye;
	}

	void PushTranslation(MatrixStack stack, const math::Vector3d& by)
	{
		const auto& slots = KnownMatrixSlots();
		WithContext([&](void* context) {
			Virtual<void (*)(void*, int)>(context, slots.matrixMode)(context, ModeOf(stack));
			Virtual<void (*)(void*)>(context, slots.pushMatrix)(context);
			Virtual<void (*)(void*, float, float, float)>(context, slots.translate)(context, static_cast<float>(by.x), static_cast<float>(by.y),
				static_cast<float>(by.z));
			return true;
		});
	}

	void PopTranslation(MatrixStack stack)
	{
		const auto& slots = KnownMatrixSlots();
		WithContext([&](void* context) {
			Virtual<void (*)(void*, int)>(context, slots.matrixMode)(context, ModeOf(stack));
			Virtual<void (*)(void*)>(context, slots.popMatrix)(context);
			return true;
		});
	}

	std::optional<ViewFog> CurrentFog()
	{
		const auto& slots = KnownSlots();
		if (!slots.known)
			return std::nullopt;
		return WithContext([&](void* context) {
			ViewFog fog;
			fog.mode = static_cast<FogMode>(Virtual<int (*)(void*)>(context, slots.getFogMode)(context));
			Virtual<void (*)(void*, unsigned char*)>(context, slots.getFogColor)(context, fog.colour.data());
			Virtual<void (*)(void*, float*, float*, float*)>(context, slots.getFogDistances)(context, &fog.start, &fog.end, &fog.fogZ);
			auto setter = reinterpret_cast<std::uintptr_t>((*reinterpret_cast<void***>(context))[slots.fogMaxDensity]);
			if (auto at = MaxDensityAt(setter))
				std::memcpy(&fog.maxDensity, static_cast<const std::uint8_t*>(context) + *at, sizeof(float));
			return fog;
		});
	}

	float ToneMappingScale()
	{
		const auto& slots = KnownSlots();
		if (!slots.known)
			return 1.0f;
		return WithContext([&](void* context) {
			std::array<float, 3> scale{1.0f, 1.0f, 1.0f};
			Virtual<void (*)(void*, std::array<float, 3>*)>(context, slots.getToneMappingScaleLinear)(context, &scale);
			return scale[0];
		}).value_or(1.0f);
	}

	void SetRenderSpace(void* const* materials, int getRenderContextSlot, int getMatrixSlot)
	{
		materials_ = materials;
		getRenderContextSlot_ = getRenderContextSlot;
		getMatrixSlot_ = getMatrixSlot;
	}

	RenderSpace CurrentRenderSpace()
	{
		if (!materials_)
			return {};
		auto* materials = *materials_;
		if (!materials)
			return {};
		auto* context = Virtual<GetRenderContextFn>(materials, getRenderContextSlot_)(materials);
		if (!context)
			return {};
		Virtual<RenderContextFn>(context, RenderContextAddRefSlot)(context);
		Matrix view{};
		Matrix model{};
		auto getMatrix = Virtual<GetMatrixFn>(context, getMatrixSlot_);
		getMatrix(context, MaterialView, &view);
		getMatrix(context, MaterialModel, &model);
		Virtual<RenderContextFn>(context, RenderContextReleaseSlot)(context);
		return {.view3D = !IsIdentity(view), .modelIdentity = IsIdentity(model)};
	}
}
