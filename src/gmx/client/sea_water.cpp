#include "gmx/client/sea_water.h"

#include "gmx/client/air.h"
#include "gmx/client/draw_host.h"
#include "gmx/client/game_files.h"
#include "gmx/client/level_renderer.h"
#include "gmx/client/render_thread.h"
#include "gmx/client/sea_water_sites.h"
#include "gmx/client/water.h"
#include "gmx/engine/client_view_patch.h"
#include "gmx/engine/double_queries.h"
#include "shaderapi/gmx_shaderapi.h"

#include <array>
#include <map>
#include <optional>

namespace gmx::client
{
	namespace
	{
		// MaterialFogMode_t
		constexpr int FogNone = 0;
		constexpr int FogLinear = 1;
		constexpr int FogLinearBelowFogZ = 2;

		/// $reflecttexture and no $refracttexture: the engine draws a reflection for it and nothing else
		constexpr const char* MirrorText = R"("Water"
{
	"$abovewater" 1
	"$surfaceprop" "water"
	"$fogcolor" "{0 0 0}"
	"$reflecttexture" "_rt_WaterReflection"
	"$reflectentities" 1
})";

		template <class Fn>
		Fn Virtual(void* object, int slot)
		{
			return (*reinterpret_cast<Fn**>(object))[slot];
		}

		struct Fog
		{
			bool enabled = false;
			std::array<float, 3> colour{};
			float start = 0.0f;
			float end = 0.0f;
		};

		/// A water material, read once: the engine's IMaterial for it, its $bottommaterial and its fog
		struct WaterMaterial
		{
			void* material = nullptr;
			std::string bottom;
			Fog fog;
		};

		/// From sea_water_sites.h
		struct Slots
		{
			// IMaterialSystem: FindMaterial(name, group, complain, prefix), GetRenderContext
			int findMaterial = 0;
			int getRenderContext = 0;
			// IMaterial: AddRef, GetMappingWidth
			int materialAddRef = 0;
			int mappingWidth = 0;
			// IMatRenderContext
			int beginRender = 0;
			int endRender = 0;
			int clearBuffers = 0;
			int fogMode = 0;
			int fogStart = 0;
			int fogEnd = 0;
			int setFogZ = 0;
			int fogColor3fv = 0;
			int fogMaxDensity = 0;
		};

		std::expected<Slots, std::string> ReadSlots()
		{
			Slots slots;
			std::string error;
			auto take = [&](int& out, const Value<int>& value) {
				if (auto got = value.Get())
					out = *got;
				else if (error.empty())
					error = got.error();
			};
			take(slots.findMaterial, sites::FindMaterialSlot);
			take(slots.getRenderContext, sites::GetRenderContextSlot);
			take(slots.materialAddRef, sites::MaterialAddRefSlot);
			take(slots.mappingWidth, sites::MappingWidthSlot);
			take(slots.beginRender, sites::BeginRenderSlot);
			take(slots.endRender, sites::EndRenderSlot);
			take(slots.clearBuffers, sites::ClearBuffersSlot);
			take(slots.fogMode, sites::FogModeSlot);
			take(slots.fogStart, sites::FogStartSlot);
			take(slots.fogEnd, sites::FogEndSlot);
			take(slots.setFogZ, sites::SetFogZSlot);
			take(slots.fogColor3fv, sites::FogColor3fvSlot);
			take(slots.fogMaxDensity, sites::FogMaxDensitySlot);
			if (!error.empty())
				return std::unexpected(error);
			return slots;
		}

		struct State
		{
			Slots slots;
			void* materials = nullptr;
			std::map<std::string, WaterMaterial, std::less<>> known;
			/// The view's water is one GMX draws, the engine only draws what it mirrors
			bool onlyMirrored = false;
			/// The last fog was for what's over the water, seen from in it
			bool drewOver = false;
			/// What the engine's told that water's material is
			void* mirror = nullptr;
		};

		State& Current()
		{
			static State state;
			return state;
		}

		const WaterMaterial& Material(const std::string& name, const char* group)
		{
			auto& state = Current();
			if (auto found = state.known.find(name); found != state.known.end())
				return found->second;
			WaterMaterial made;
			made.material = Virtual<void* (*)(void*, const char*, const char*, bool, const char*)>(state.materials, state.slots.findMaterial)(state.materials,
				name.c_str(), group, true, nullptr);
			if (made.material)
				Virtual<void (*)(void*)>(made.material, state.slots.materialAddRef)(made.material);
			if (auto vmt = LoadVmt("materials/" + Normalized(name) + ".vmt"))
			{
				made.bottom = std::string(vmt->Get("$bottommaterial").value_or(""));
				made.fog.enabled = vmt->Number("$fogenable").value_or(0.0) != 0.0;
				if (auto colour = vmt->Get("$fogcolor"); colour && ColourOf(*colour))
					made.fog.colour = *ColourOf(*colour);
				made.fog.start = static_cast<float>(vmt->Number("$fogstart").value_or(0.0));
				made.fog.end = static_cast<float>(vmt->Number("$fogend").value_or(0.0));
			}
			return state.known.emplace(name, std::move(made)).first->second;
		}

		/// The surface's material, or its bottom's from under it
		const WaterMaterial& Seen(const std::string& surface, bool eyeIn)
		{
			const auto& top = Material(surface, "World textures");
			if (!eyeIn || top.bottom.empty())
				return top;
			return Material(top.bottom, "Other textures");
		}

		math::Vector3d Frame()
		{
			return engine::ClientFrame().value_or(math::Vector3d{});
		}

		void* Mirror()
		{
			auto& state = Current();
			if (!state.mirror)
			{
				state.mirror = HostNow().ShaderApi()->MakeMaterial(state.materials, "gmx/mirrored_water", MirrorText);
				// it has no textures until it's asked for something they decide
				if (state.mirror)
					Virtual<int (*)(void*)>(state.mirror, state.slots.mappingWidth)(state.mirror);
			}
			return state.mirror;
		}

		bool SeenFrom(const math::Vector3d& eye, engine::ViewWater& out)
		{
			auto water = SeaSeenFrom(eye, Frame());
			Current().onlyMirrored = false;
			if (void* top = water && !water->eyeIn ? Material(water->material, "World textures").material : nullptr; DrawsWater(top))
			{
				// drawn without the engine's help from over it, but for a mirror
				void* mirror = MirrorsExactly(top) && SeaMaybeInView(eye, Frame()) ? Mirror() : nullptr;
				Current().onlyMirrored = mirror != nullptr;
				// the eye is always near enough to it
				out = {water->id, false, 0.0f, static_cast<float>(water->height), mirror};
				return mirror != nullptr;
			}
			// the engine draws a reflection for any water it's told of that's near enough or $forceexpensive
			if (!water || (!water->eyeIn && (!SeaMaybeInView(eye, Frame()) || (HasAir() && SeaMirrorsSky(eye, Frame()) >= 1.0))))
				return false;
			const auto& material = Seen(water->material, water->eyeIn);
			if (!material.material)
				return false;
			out = {water->id, water->eyeIn, static_cast<float>(water->distance), static_cast<float>(water->height), material.material};
			return true;
		}

		void SetFog(int id, bool eyeAbove)
		{
			auto& state = Current();
			const auto& slots = state.slots;
			auto water = SeaById(id, Frame());
			auto* context = Virtual<void* (*)(void*)>(state.materials, slots.getRenderContext)(state.materials);
			if (!context)
				return;
			Virtual<void (*)(void*)>(context, slots.beginRender)(context);
			// what was drawn for the surface to show is still there, and past the water's end nothing covers it. The clear colour
			// is the fog's
			if (!eyeAbove && state.drewOver && HostNow().ShaderApi())
				Virtual<void (*)(void*, bool, bool, bool)>(context, slots.clearBuffers)(context, true, false, false);
			state.drewOver = eyeAbove;
			const auto* material = water ? &Seen(water->material, !eyeAbove) : nullptr;
			if (material && material->fog.enabled && !(eyeAbove && state.onlyMirrored))
			{
				Virtual<void (*)(void*, float)>(context, slots.setFogZ)(context, static_cast<float>(water->height));
				Virtual<void (*)(void*, int)>(context, slots.fogMode)(context, eyeAbove ? FogLinearBelowFogZ : FogLinear);
				auto colour = material->fog.colour;
				for (std::size_t i = 0; water->color && i < colour.size(); ++i)
					colour[i] = (*water->color)[i] / 255.0f;
				Virtual<void (*)(void*, const float*)>(context, slots.fogColor3fv)(context, colour.data());
				Virtual<void (*)(void*, float)>(context, slots.fogStart)(context, material->fog.start);
				Virtual<void (*)(void*, float)>(context, slots.fogEnd)(context, material->fog.end);
				Virtual<void (*)(void*, float)>(context, slots.fogMaxDensity)(context, 1.0f);
				if (auto* api = eyeAbove ? nullptr : HostNow().ShaderApi())
					QueueOnRenderThread([api] { api->SetUnderWater(); });
			}
			else
				Virtual<void (*)(void*, int)>(context, slots.fogMode)(context, FogNone);
			Virtual<void (*)(void*)>(context, slots.endRender)(context);
		}

		bool BoxIn(int id, const math::Vector3d& mins, const math::Vector3d& maxs)
		{
			// what's under it is drawn with the rest
			return !Current().onlyMirrored && BoxInSea(id, mins, maxs, Frame());
		}
	}

	std::expected<void, std::string> InstallSeaWater()
	{
		auto& state = Current();
		auto slots = ReadSlots();
		if (!slots)
			return std::unexpected(slots.error());
		state.slots = *slots;
		state.materials = HostNow().Materials();
		if (!state.materials)
			return std::unexpected("no material system");
		engine::SetWaterQueries({&SeenFrom, &SetFog, &BoxIn});
		return {};
	}
}
