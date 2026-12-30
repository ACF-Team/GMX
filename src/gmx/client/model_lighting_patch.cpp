#include "gmx/client/model_lighting_patch.h"

#include "gmx/client/draw_host.h"
#include "gmx/client/model_lighting_sites.h"
#include "gmx/client/render_thread.h"
#include "gmx/client/sun_shadows.h"
#include "gmx/engine/double_queries.h"
#include "gmx/engine/trace_patch.h"
#include "gmx/hooking/detour.h"
#include "gmx/level/level.h"
#include "gmx/log.h"
#include "gmx/world/model_lighting.h"
#include "gmx/world/sky_light.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <deque>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace gmx::client
{
	namespace
	{
		/// HACKLIGHTCACHEFLAGS_HASSWITCHABLELIGHTSTYLE | HACKLIGHTCACHEFLAGS_HASNONSWITCHABLELIGHTSTYLE
		constexpr std::uint32_t LightStyleFlags = 0x3;

		/// dworldlight_t as the engine keeps it, version 0
		struct EngineLight
		{
			float origin[3];
			float intensity[3];
			float normal[3];
			std::int32_t cluster;
			std::int32_t type;
			std::int32_t style;
			float stopdot;
			float stopdot2;
			float exponent;
			float radius;
			float constantAttn;
			float linearAttn;
			float quadraticAttn;
			std::int32_t flags;
			std::int32_t texinfo;
			std::int32_t owner;
		};
		static_assert(sizeof(EngineLight) == 0x58);

		using ComputeStaticFn = const std::byte* (*)(std::byte* cache, const float* origin, int leaf, bool staticProp);
		using AddWorldLightFn = const std::byte* (*)(void* light, void* zBuffer, std::byte* state, std::byte* info, const float* origin,
			const std::byte* vis, bool dynamic, bool ignoreVis, bool ignoreVisTest);
		using InitCacheFn = void (*)();
		using ComputeVertexLightingFn = void (*)(void* self, void* model, const void* matrix, const std::byte* lightingState, void* colors,
			bool useConstDir, float constDir);

		/// Max local world lights in LightingState_t::locallight
		constexpr int MaxLocalLights = 4;
		constexpr std::size_t MaxLightingStateBytes = 0x80;

		struct Snapshot
		{
			math::Vector3d frame;
			/// A GMX map with light, and its world lights as the engine's, in the frame
			std::shared_ptr<const level::Level> level;
			/// The ambient light everywhere, on a map that's lit live
			std::optional<level::Level::Cube> live;
			/// Fallback ambient cube when baked AmbientAt has no nearby sample (e.g. far chunks)
			std::optional<level::Level::Cube> fallback;
			/// Stable per-level array of EngineLight so CModelRender::TimeAverageLightingState (r_lightaverage) never sees
			/// light pointer churn or use-after-free across chunk shifts and sun moves
			std::shared_ptr<const std::vector<EngineLight>> lights;
		};

		/// A replaced snapshot's lights stay alive this many updates: lighting states copied out of the cache point at them
		constexpr int RetiredUpdates = 16;

		/// Where CBaseLightCache keeps what's set, from model_lighting_sites.h
		struct CacheLayout
		{
			std::ptrdiff_t hasSkylight = 0;
			std::ptrdiff_t staticState = 0;
			std::ptrdiff_t stateLightCount = 0;
			std::ptrdiff_t stateLocalLights = 0;
			std::size_t lightingStateSize = 0;
			std::ptrdiff_t lightingFlags = 0;
			std::ptrdiff_t lightStyles = 0;
			std::size_t lightStyleBytes = 0;
		};

		struct State
		{
			CacheLayout layout;
			std::optional<Detour> detour;
			std::optional<Detour> addWorldLightDetour;
			std::optional<Detour> computeVertexLightingDetour;
			ComputeStaticFn original = nullptr;
			AddWorldLightFn addWorldLight = nullptr;
			InitCacheFn initCache = nullptr;
			ComputeVertexLightingFn computeVertexLighting = nullptr;
			std::atomic<std::shared_ptr<const Snapshot>> snapshot;

			// main thread
			bool keyed = false;
			bool cacheDirty = false;
			bool deferCacheReset = false;
			std::optional<math::Vector3d> frame;
			std::shared_ptr<const level::Level> keyLevel;
			std::optional<world::SkyLight> keySky;
			/// Stable light storage for keyLevel; only origins are updated in-place on frame shifts while synced
			std::shared_ptr<std::vector<EngineLight>> levelLights;
			std::deque<std::pair<std::shared_ptr<const Snapshot>, int>> retired;
		};

		/// Fallback sky ambient cube built from the map's world lights, so live maps or far chunks never fall back to the
		/// stub BSP's black cube before RenderSunShadows runs or outside baked ambient cells
		std::optional<world::SkyLight> DefaultSkyOf(const level::Level& level)
		{
			math::Vector3d ambient;
			math::Vector3d sunlight;
			math::Vector3d mapSun{0.0, 0.0, -1.0};
			bool hasSun = false;
			for (const auto& light : level.light.worldLights)
			{
				math::Vector3d intensity{light.intensity[0], light.intensity[1], light.intensity[2]};
				if (light.type == world::EmitSkylight && !hasSun)
				{
					hasSun = true;
					sunlight = intensity;
					auto dir = math::Vector3d{light.normal[0], light.normal[1], light.normal[2]};
					if (math::LengthSqr(dir) > 1e-6)
						mapSun = math::Normalized(dir);
				}
				else if (light.type == world::EmitSkyAmbient)
				{
					ambient += intensity;
				}
			}
			if (math::Dot(ambient, ambient) <= 0.0 && math::Dot(sunlight, sunlight) <= 0.0)
				return std::nullopt;
			return world::SkyLightOf(ambient, -mapSun, -mapSun, sunlight);
		}

		State& Current()
		{
			static State state;
			return state;
		}

		EngineLight Placed(const gmxmap::WorldLight& light, const math::Vector3d& frame)
		{
			EngineLight out{};
			for (std::size_t axis = 0; axis < 3; ++axis)
			{
				out.origin[axis] = static_cast<float>(light.origin[axis] - frame[axis]);
				out.intensity[axis] = light.intensity[axis];
				out.normal[axis] = light.normal[axis];
			}
			out.cluster = -1;
			out.type = light.type;
			out.style = light.style;
			out.stopdot = light.stopdot;
			out.stopdot2 = light.stopdot2;
			out.exponent = light.exponent;
			out.radius = light.radius;
			out.constantAttn = light.constantAttn;
			out.linearAttn = light.linearAttn;
			out.quadraticAttn = light.quadraticAttn;
			out.flags = static_cast<std::int32_t>(light.flags);
			return out;
		}

		/// Sets the cache entry's static lighting state to just the cube, light styles off, and gives the state
		std::byte* SetAmbient(const CacheLayout& layout, std::byte* cache, const level::Level::Cube& cube, bool staticProp)
		{
			auto* lightingState = cache + layout.staticState;
			std::memcpy(lightingState, cube.data(), sizeof(cube));
			std::int32_t none = 0;
			std::memcpy(lightingState + layout.stateLightCount, &none, sizeof(none));
			cache[layout.hasSkylight] = std::byte{0};
			if (!staticProp)
			{
				std::uint32_t flags;
				std::memcpy(&flags, cache + layout.lightingFlags, sizeof(flags));
				flags &= ~LightStyleFlags;
				std::memcpy(cache + layout.lightingFlags, &flags, sizeof(flags));
				std::memset(cache + layout.lightStyles, 0, layout.lightStyleBytes);
			}
			return lightingState;
		}

		/// A model on a GMX map with light: the ambient samples around it or the live sky, then the world lights without a light
		/// style whose radius reaches it, and the sun, the engine choosing the brightest and checking each gets there
		const std::byte* LightOnLevel(State& state, const Snapshot& snapshot, std::byte* cache, const float* origin, const std::byte* vis,
			bool staticProp)
		{
			auto at = math::Vector3d{origin[0], origin[1], origin[2]} + snapshot.frame;
			auto cube = snapshot.live ? snapshot.live : snapshot.level->AmbientAt(at);
			if (!cube)
				cube = snapshot.fallback;
			if (!cube)
				return vis;
			auto* lightingState = SetAmbient(state.layout, cache, *cube, staticProp);
			if (!snapshot.lights)
				return vis;
			for (const auto& light : *snapshot.lights)
			{
				if (light.type == world::EmitSkyAmbient)
					continue;
				if (light.type == world::EmitSkylight)
				{
					// the engine's own original, past AddWorldLightHook
					engine::SkyOnMiss sky;
					state.addWorldLight(const_cast<EngineLight*>(&light), nullptr, lightingState, cache, origin, vis, false, true, false);
					continue;
				}
				if (light.style != 0)
					continue;
				float dx = light.origin[0] - origin[0], dy = light.origin[1] - origin[1], dz = light.origin[2] - origin[2];
				if (light.radius > 0.0f && dx * dx + dy * dy + dz * dz > light.radius * light.radius)
					continue;
				state.addWorldLight(const_cast<EngineLight*>(&light), nullptr, lightingState, cache, origin, vis, false, true, false);
			}
			return vis;
		}

		/// On a GMX map, in the static lighting and the dynamic lighting the engine works out again each frame for a moving
		/// model: the sun's test for the sky past a model finds it where nothing's in the way, and no light is held to the
		/// stub's PVS, which says nothing about where the map's lamps are
		const std::byte* AddWorldLightHook(void* light, void* zBuffer, std::byte* lightingState, std::byte* info, const float* origin,
			const std::byte* vis, bool dynamic, bool ignoreVis, bool ignoreVisTest)
		{
			auto& state = Current();
			if (!level::CurrentLevel())
				return state.addWorldLight(light, zBuffer, lightingState, info, origin, vis, dynamic, ignoreVis, ignoreVisTest);
			if (static_cast<const EngineLight*>(light)->type == world::EmitSkylight)
			{
				engine::SkyOnMiss sky;
				return state.addWorldLight(light, zBuffer, lightingState, info, origin, vis, dynamic, true, ignoreVisTest);
			}
			return state.addWorldLight(light, zBuffer, lightingState, info, origin, vis, dynamic, true, ignoreVisTest);
		}

		const std::byte* ComputeStaticHook(std::byte* cache, const float* origin, int leaf, bool staticProp)
		{
			auto& state = Current();
			const auto* vis = state.original(cache, origin, leaf, staticProp);
			auto snapshot = state.snapshot.load();
			if (snapshot && snapshot->level)
				return LightOnLevel(state, *snapshot, cache, origin, vis, staticProp);
			return vis;
		}

		/// On a realtime GMX map drawn with GMX's shader API, the shaders draw the sun themselves and SetLight suppresses
		/// the engine's EmitSkylight. CPU-baked static vertex lighting (r_PhysPropStaticLighting / static props) bypasses
		/// SetLight, so strip EmitSkylight here to prevent baking a duplicate unshadowed sun into ColorMesh
		void ComputeVertexLightingHook(void* self, void* model, const void* matrix, const std::byte* lightingState, void* colors,
			bool useConstDir, float constDir)
		{
			auto& state = Current();
			auto snapshot = state.snapshot.load();
			if (!lightingState || !snapshot || !snapshot->live || !HasDrawHost() || !HostNow().ShaderApi())
				return state.computeVertexLighting(self, model, matrix, lightingState, colors, useConstDir, constDir);

			const auto& layout = state.layout;
			std::int32_t count = 0;
			std::memcpy(&count, lightingState + layout.stateLightCount, sizeof(count));
			if (count <= 0 || count > MaxLocalLights || layout.lightingStateSize > MaxLightingStateBytes)
				return state.computeVertexLighting(self, model, matrix, lightingState, colors, useConstDir, constDir);

			const EngineLight* kept[MaxLocalLights]{};
			std::int32_t keptCount = 0;
			for (std::int32_t i = 0; i < count; ++i)
			{
				const EngineLight* light = nullptr;
				std::memcpy(&light, lightingState + layout.stateLocalLights + static_cast<std::ptrdiff_t>(i) * sizeof(light), sizeof(light));
				if (light && light->type == world::EmitSkylight)
					continue;
				kept[keptCount++] = light;
			}
			if (keptCount == count)
				return state.computeVertexLighting(self, model, matrix, lightingState, colors, useConstDir, constDir);

			alignas(16) std::byte filtered[MaxLightingStateBytes];
			std::memcpy(filtered, lightingState, layout.lightingStateSize);
			std::memcpy(filtered + layout.stateLightCount, &keptCount, sizeof(keptCount));
			std::memcpy(filtered + layout.stateLocalLights, kept, sizeof(kept));
			state.computeVertexLighting(self, model, matrix, filtered, colors, useConstDir, constDir);
		}

		std::expected<CacheLayout, std::string> LocateLayout()
		{
			CacheLayout layout;
			std::string error;
			auto read = [&]<class T>(const Value<T>& value, T& out) {
				if (auto got = value.Get())
					out = *got;
				else if (error.empty())
					error = got.error();
			};
			read(sites::CacheHasSkylight, layout.hasSkylight);
			read(sites::CacheStaticState, layout.staticState);
			read(sites::StateLightCount, layout.stateLightCount);
			read(sites::StateLocalLights, layout.stateLocalLights);
			read(sites::LightingStateSize, layout.lightingStateSize);
			read(sites::CacheLightingFlags, layout.lightingFlags);
			read(sites::CacheLightStyles, layout.lightStyles);
			read(sites::LightStyleBytes, layout.lightStyleBytes);
			if (!error.empty())
				return std::unexpected(error);
			// the ambient cube is copied over r_boxcolor, which numlights follows
			if (layout.stateLightCount != static_cast<std::ptrdiff_t>(sizeof(level::Level::Cube)))
				return std::unexpected("LightingState_t's ambient cube isn't the size GMX's is");
			return layout;
		}
	}

	std::expected<void, std::string> ModelLightingPatch::Apply(const ModuleImage& image)
	{
		auto& state = Current();
		auto computeStatic = sites::ComputeStaticLighting.Resolve(image);
		if (!computeStatic)
			return std::unexpected(computeStatic.error());
		auto addWorldLight = sites::AddWorldLight.Resolve(image);
		if (!addWorldLight)
			return std::unexpected(addWorldLight.error());
		auto initCache = sites::InitLightingCache.Resolve(image);
		if (!initCache)
			return std::unexpected(initCache.error());
		auto layout = LocateLayout();
		if (!layout)
			return std::unexpected(layout.error());
		state.layout = *layout;

		auto addWorldLightDetour = Detour::Create(reinterpret_cast<void*>(addWorldLight->Address()), reinterpret_cast<void*>(&AddWorldLightHook));
		if (!addWorldLightDetour)
			return std::unexpected(addWorldLightDetour.error());
		state.addWorldLight = addWorldLightDetour->Original<AddWorldLightFn>();
		if (auto enabled = addWorldLightDetour->Enable(); !enabled)
			return enabled;
		state.addWorldLightDetour = std::move(*addWorldLightDetour);
		state.initCache = reinterpret_cast<InitCacheFn>(initCache->Address());
		auto detour = Detour::Create(reinterpret_cast<void*>(computeStatic->Address()), reinterpret_cast<void*>(&ComputeStaticHook));
		if (!detour)
			return std::unexpected(detour.error());
		state.original = detour->Original<ComputeStaticFn>();
		if (auto enabled = detour->Enable(); !enabled)
			return enabled;
		state.detour = std::move(*detour);

		if (auto computeVertex = sites::ComputeVertexLighting.Resolve(image))
		{
			auto vertexDetour = Detour::Create(reinterpret_cast<void*>(computeVertex->Address()), reinterpret_cast<void*>(&ComputeVertexLightingHook));
			if (vertexDetour)
			{
				state.computeVertexLighting = vertexDetour->Original<ComputeVertexLightingFn>();
				if (auto enabled = vertexDetour->Enable())
					state.computeVertexLightingDetour = std::move(*vertexDetour);
				else
					Log::Warning("model lighting: static vertex lighting filter failed to enable: {}", enabled.error());
			}
			else
				Log::Warning("model lighting: static vertex lighting filter detour failed: {}", vertexDetour.error());
		}
		else
			Log::Warning("model lighting: static vertex lighting filter skipped: {}", computeVertex.error());

		return {};
	}

	void SetModelLightingDeferCacheReset(bool defer)
	{
		Current().deferCacheReset = defer;
	}

	void UpdateModelLighting(bool allowCacheReset)
	{
		auto& state = Current();
		if (!state.detour)
			return;
		// When RenderView is hooked, wait for main RenderView instead of mutating the snapshot or s_LightingCache during
		// FRAME_START while mat_queue_mode 2's render thread may still be drawing the previous frame
		if (!allowCacheReset && state.deferCacheReset)
			return;

		for (auto& [snapshot, updates] : state.retired)
			--updates;
		while (!state.retired.empty() && state.retired.front().second <= 0)
			state.retired.pop_front();

		auto frame = engine::ClientFrame().value_or(math::Vector3d{});
		auto level = level::CurrentLevel();
		// On a live map, keep the last valid sky for this level or fall back to the map's world lights if CurrentSkyLight()
		// hasn't populated yet, so props never temporarily fall back to the stub BSP's black ambient cube
		std::optional<world::SkyLight> sky;
		if (level && level->light.live)
		{
			sky = CurrentSkyLight();
			if (!sky && level == state.keyLevel && state.keySky)
				sky = state.keySky;
			if (!sky)
				sky = DefaultSkyOf(*level);
		}
		// a sky that changes less than this share of itself is the same one
		constexpr double Same = 0.02;
		auto close = [](const math::Vector3d& a, const math::Vector3d& b) { return math::Distance(a, b) <= Same * std::max(math::Length(a), math::Length(b)); };
		bool sameSky = sky.has_value() == state.keySky.has_value() && (!sky || (close(sky->sky, state.keySky->sky) && close(sky->ground, state.keySky->ground)));
		bool changed = !(state.keyed && state.frame == frame && level == state.keyLevel && sameSky);

		if (!changed && !state.cacheDirty)
			return;

		std::shared_ptr<Snapshot> next;
		bool shiftOriginsInPlace = false;
		if (changed)
		{
			const bool sameLevel = state.keyed && level == state.keyLevel;
			const bool frameChanged = !state.keyed || state.frame != frame;
			next = std::make_shared<Snapshot>();
			next->frame = frame;
			if (level && (level->light.Baked() || sky))
			{
				if (sky)
					next->live = sky->Cube();
				else if (auto fallback = DefaultSkyOf(*level))
					next->fallback = fallback->Cube();
				next->level = level;
				if (sameLevel && state.levelLights && state.levelLights->size() == level->light.worldLights.size())
				{
					next->lights = state.levelLights;
					shiftOriginsInPlace = frameChanged;
				}
				else
				{
					auto lights = std::make_shared<std::vector<EngineLight>>();
					lights->reserve(level->light.worldLights.size());
					for (const auto& light : level->light.worldLights)
						lights->push_back(Placed(light, frame));
					state.levelLights = std::move(lights);
					next->lights = state.levelLights;
				}
			}
			else
			{
				state.levelLights.reset();
			}
			state.keyed = true;
			state.frame = frame;
			state.keyLevel = level;
			state.keySky = sky;
		}

		// Under mat_queue_mode 2, the previous frame's DrawModelExecute can still be reading s_LightingCache on the render
		// thread when this frame enters RenderView. Lock IMaterialSystem so that queued job finishes before we update light
		// origins in-place, swap the snapshot, and zero s_LightingCache via R_StudioInitLightingCache
		state.cacheDirty = false;
		std::shared_ptr<const Snapshot> old;
		WithRenderThreadSynced([&] {
			if (shiftOriginsInPlace && state.levelLights && level)
			{
				auto& lights = *state.levelLights;
				for (std::size_t i = 0; i < lights.size(); ++i)
				{
					for (std::size_t axis = 0; axis < 3; ++axis)
						lights[i].origin[axis] = static_cast<float>(level->light.worldLights[i].origin[axis] - frame[axis]);
				}
			}
			if (next)
				old = state.snapshot.exchange(std::move(next));
			state.initCache();
		});
		if (old)
			state.retired.emplace_back(std::move(old), RetiredUpdates);
	}
}
