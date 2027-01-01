#include "gmx/client/sun_shadows.h"

#include "gmx/client/air.h"
#include "gmx/client/draw_host.h"
#include "gmx/client/frame_profile.h"
#include "gmx/client/level_renderer.h"
#include "gmx/client/live_meshes.h"
#include "gmx/client/render_thread.h"
#include "gmx/level/level.h"
#include "gmx/log.h"
#include "gmx/world/keyvalue_text.h"
#include "gmx/world/sun_path.h"
#include "shaderapi/gmx_shaderapi.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <numbers>
#include <tuple>
#include <windows.h>
#include <d3d9.h>

namespace gmx::client
{
	namespace
	{
		/// IMaterialSystem::CreateNamedRenderTargetTextureEx (level_renderer_sites.h)
		constexpr int CreateRenderTargetSlot = 85;
		using CreateRenderTargetFn = void* (*)(void* materials, const char* name, int width, int height, int size, int format, int depth, unsigned flags, unsigned moreFlags);
		constexpr int SizeAsGiven = 0;
		constexpr int NoDepth = 2;
		/// ImageFormat: IMAGE_FORMAT_NV_DST24, a D24S8 depth texture, and IMAGE_FORMAT_NV_NULL, a target without memory
		constexpr int DepthFormat = 31;
		constexpr int NullFormat = 36;
		/// TEXTUREFLAGS_CLAMPS | TEXTUREFLAGS_CLAMPT | TEXTUREFLAGS_NOMIP | TEXTUREFLAGS_NOLOD
		constexpr unsigned TextureFlags = 0x4 | 0x8 | 0x100 | 0x200;
		/// emittype_t's emit_skylight
		constexpr int SkyLight = 3;
		/// emit_skyambient
		constexpr int SkyAmbient = 5;

		/// What RenderSunShadows last had
		SunShadows* last = nullptr;
		/// ShadowPass's
		std::optional<math::Vector3d> passEye;

		template <class Fn>
		Fn Virtual(void* object, int slot)
		{
			return (*static_cast<Fn* const*>(object))[slot];
		}

		std::optional<math::Vector3d> SunDirection(const level::Level& level)
		{
			for (const auto& light : level.light.worldLights)
			{
				if (light.type == SkyLight)
					return math::Normalized(math::Vector3d{light.normal[0], light.normal[1], light.normal[2]});
			}
			return std::nullopt;
		}

		SunKeys ReadSunKeys(const level::Level& level)
		{
			SunKeys keys;
			for (const auto& block : world::ParseKeyValueBlocks(level.entities))
			{
				if (block.Get("classname") != "light_environment")
					continue;
				if (auto follows = block.Number("sunfollowsenvsun"))
					keys.followsEnvSun = *follows != 0.0;
				if (auto minutes = block.Number("daycycle"))
					keys.dayCycle = std::max(0.0, *minutes);
				if (auto hour = block.Number("timeofday"))
					keys.timeOfDay = *hour;
				break;
			}
			return keys;
		}

		/// This frame's sun: gmx_sundir.request's, else the brightest star's in the air there is, else the day cycle's, env_sun's
		/// or the map's light_environment
		void MapSun(SunShadows& state, const level::Level& level)
		{
			if (state.keysLevel != &level)
			{
				state.keys = ReadSunKeys(level);
				state.keysLevel = &level;
				state.kept = {};
				Log::Info("sun shadows: follows env_sun {}, day cycle {} minutes from hour {}", state.keys.followsEnvSun ? "yes" : "no",
					state.keys.dayCycle, state.keys.timeOfDay);
			}
			state.sunScale = 1.0;
			state.sunHour.reset();
			state.sun = state.sunOverride ? state.sunOverride : SunDirection(level);
			if (state.sunOverride)
				state.sunScale = world::SunBrightness(-state.sun->z);
			if (state.sunOverride || !state.sun)
				return;
			if (const auto air = CurrentAirLight(); air && !HostNow().Heavens().stars.empty())
			{
				state.sun = -air->toStar;
				state.sunScale = math::Dot(air->starlight, air->starlight) > 1e-12 ? 1.0 : 0.0;
				return;
			}
			if (auto now = state.keys.dayCycle > 0.0 ? HostNow().Time() : std::nullopt)
			{
				double hour = state.keys.timeOfDay + *now / (state.keys.dayCycle * 60.0) * 24.0;
				state.sunHour = std::fmod(hour, 24.0);
				auto toward = math::Normalized(world::DayCycleSun(-*state.sun, *state.sunHour));
				state.sun = -toward;
				state.sunScale = world::SunBrightness(toward.z);
				return;
			}
			auto toward = state.keys.followsEnvSun ? HostNow().EnvSun() : std::nullopt;
			if (!toward)
				return;
			if (math::Length(*toward) > 0.5)
			{
				state.sun = -math::Normalized(*toward);
				state.sunScale = world::SunBrightness(-state.sun->z);
			}
		}

		void UpdateSun(SunShadows& state, const level::Level& level)
		{
			MapSun(state, level);
			const auto& stars = HostNow().Heavens().stars;
			if (state.sunOverride || !state.sun || CurrentAirLight() || stars.empty())
				return;
			// gmx_star's and gmx_day_cycle's. The map's own sun is among them too, and stays as it is
			const auto toward = stars.front().position ? *stars.front().position - state.eye : stars.front().direction;
			if (math::Length(toward) <= 0.0 || math::Dot(math::Normalized(toward), -*state.sun) > 1.0 - 1e-9)
				return;
			state.sun = -math::Normalized(toward);
			state.sunScale = world::SunBrightness(-state.sun->z);
		}

		/// The light of the sun UpdateSun found and of the sky around it
		void UpdateLight(SunShadows& state, const level::Level& level)
		{
			state.sunlight = {};
			state.sky.reset();
			auto mapSun = SunDirection(level);
			if (!state.sun || !mapSun)
				return;
			math::Vector3d ambient;
			for (const auto& light : level.light.worldLights)
			{
				// vrad's intensity is already over 255, like the luxels
				math::Vector3d intensity{light.intensity[0], light.intensity[1], light.intensity[2]};
				if (light.type == SkyLight && math::Dot(state.sunlight, state.sunlight) == 0.0)
					state.sunlight = intensity * state.sunScale;
				else if (light.type == SkyAmbient)
					ambient += intensity;
			}
			if (const auto air = CurrentAirLight(); air && !state.sunOverride)
			{
				state.sunlight = air->starlight;
				if (level.light.live)
				{
					state.sky = air->sky;
					state.skyHere = air->skyHere;
				}
				return;
			}
			if (level.light.live)
				state.sky = state.skyHere = world::SkyLightOf(ambient, -*mapSun, -*state.sun, state.sunlight);
		}

		std::optional<math::Vector3d> Sun(const SunShadows& state)
		{
			return state.sun;
		}

		/// Reloading materials gives the render targets other device textures than the ones here
		bool Replaced(const SunShadows& state)
		{
			auto* api = HostNow().ShaderApi();
			return api && std::ranges::any_of(state.deviceDepth, [api](IDirect3DTexture9* texture) { return texture && api->TextureLetGo(texture); });
		}

		bool MakeTextures(SunShadows& state, int resolution)
		{
			if (resolution != state.resolution)
			{
				if (state.resolution)
					state.otherTargets[state.resolution] = {state.dummy, state.depth, state.deviceDepth, state.made, state.failed};
				auto kept = state.otherTargets[resolution];
				state.dummy = kept.dummy;
				state.depth = kept.depth;
				state.deviceDepth = kept.deviceDepth;
				state.made = kept.made;
				state.failed = kept.failed;
				state.resolution = resolution;
				state.kept = {};
			}
			if (state.made && Replaced(state))
			{
				// the render thread may still have them in a draw
				QueueOnRenderThread([old = state.deviceDepth] {
					for (auto* texture : old)
					{
						if (texture)
							texture->Release();
					}
				});
				state.deviceDepth = {};
				state.made = false;
				state.kept = {};
			}
			if (state.made || state.failed)
				return state.made;
			state.failed = true;
			const auto prefix = state.id ? std::format("_rt_gmx_sun{}", state.id) : std::string("_rt_gmx_sun");
			state.dummy = MakeNoColour(std::format("{}_dummy_{}", prefix, resolution), resolution);
			for (int c = 0; c < SunCascades; ++c)
			{
				std::tie(state.depth[c], state.deviceDepth[c]) = MakeDepthTarget(std::format("{}_{}_{}", prefix, resolution, c), resolution);
				// without a device texture there's nothing to draw into
				if (!state.depth[c] || !state.deviceDepth[c])
					return false;
			}
			if (!state.dummy)
				return false;
			state.failed = false;
			state.made = true;
			Log::Info("sun shadows: {} cascades of {}x{}", SunCascades, resolution, resolution);
			return true;
		}

		/// The shaders' constants for cascades seen from the frame
		GmxSunConstants Constants(const SunShadows& state, const std::array<SunCascade, SunCascades>& cascades, const math::Vector3d& frame,
			const math::Vector3d& sun, const level::Level& level)
		{
			GmxSunConstants constants{};
			auto toSun = -sun;
			constants.direction[0] = static_cast<float>(toSun.x);
			constants.direction[1] = static_cast<float>(toSun.y);
			constants.direction[2] = static_cast<float>(toSun.z);
			for (const auto& light : level.light.worldLights)
			{
				if (light.type == SkyLight)
				{
					// vrad's intensity is already over 255, like the luxels
					for (int i = 0; i < 3; ++i)
						constants.engineSun[i] = light.normal[i];
					break;
				}
			}
			for (std::size_t i = 0; i < 3; ++i)
				constants.colour[i] = static_cast<float>(state.sunlight[i]);
			if (state.sky)
			{
				for (std::size_t i = 0; i < 3; ++i)
				{
					constants.sky[i] = static_cast<float>(state.sky->sky[i]);
					constants.ground[i] = static_cast<float>(state.sky->ground[i]);
				}
				constants.sky[3] = 1.0f;
			}
			for (int c = 0; c < SunCascades; ++c)
			{
				const auto& cascade = cascades[static_cast<std::size_t>(c)];
				auto origin = cascade.origin - frame;
				double side = 2.0 * cascade.extent;
				double range = cascade.zFar - cascade.zNear;
				auto row = [&](int r, const math::Vector3d& axis, double scale, double offset) {
					auto* out = constants.cascades[c][r];
					out[0] = static_cast<float>(axis.x * scale);
					out[1] = static_cast<float>(axis.y * scale);
					out[2] = static_cast<float>(axis.z * scale);
					out[3] = static_cast<float>(offset);
				};
				row(0, cascade.right, 1.0 / side, (cascade.extent - math::Dot(origin, cascade.right)) / side);
				row(1, cascade.up, -1.0 / side, (cascade.extent + math::Dot(origin, cascade.up)) / side);
				row(2, cascade.forward, 1.0 / range, (-math::Dot(origin, cascade.forward) - cascade.zNear) / range);
				constants.texel[c] = static_cast<float>(cascade.texel);
			}
			// the shader gets the lightmap times the material's tint and GetLightMapScaleFactor: LDR's is 2^2.2, HDR
			// integer's 16, HDR float's 1
			int hdr = CurrentHdrType();
			constants.colour[3] = hdr == 1 ? 1.0f / 16.0f : hdr == 2 ? 1.0f : static_cast<float>(1.0 / std::pow(2.0, 2.2));
			constants.mode[0] = state.debugMode;
			constants.mode[1] = level.world.lighting == gmxmap::Realtime ? 1.0f : 0.0f;
			// there's one map of them, the other views' leaves are in their cascades
			constants.mode[3] = state.id == 0 ? 1.0f : 0.0f;
			return constants;
		}

		/// Nothing reads the cascades without a GMX level to render them for
		void Unbind(SunShadows& state)
		{
			if (!state.bound)
				return;
			state.bound = false;
			state.sky.reset();
			state.kept = {};
			auto* api = HostNow().ShaderApi();
			QueueOnRenderThread([api] { api->SetSun(GmxSunConstants{}, nullptr); });
		}

		struct SunQuality
		{
			int resolution;
			int cascades;
			int taps;
		};

		/// gmx_sun_quality's levels: none, low, medium, high
		SunQuality Quality(int level)
		{
			switch (level)
			{
			case 0:
				return {2048, 0, 12};
			case 1:
				return {1024, SunCascades - 1, 4};
			case 3:
				return {4096, SunCascades, 12};
			default:
				return {2048, SunCascades, 12};
			}
		}

		void Render(SunShadows& state, const SunView* view, const SunPass& pass)
		{
			auto level = HostNow().Level();
			// a baked map's lightmaps have the sun: its cascades are only for the debug views
			if (!level || !view || !HostNow().ShaderApi() || (level->world.lighting != gmxmap::Realtime && state.debugMode == 0.0f))
				return Unbind(state);
			state.eye = view->origin + view->frame;
			UpdateSun(state, *level);
			UpdateLight(state, *level);
			auto sun = Sun(state);
			if (!sun)
			{
				if (!state.noSunLogged)
					Log::Warning("sun shadows: the level has no sun among its {} world lights", level->light.worldLights.size());
				state.noSunLogged = true;
				return;
			}
			auto* api = HostNow().ShaderApi();
			auto quality = Quality(HostNow().SunQuality());
			if (!pass || !MakeTextures(state, quality.resolution))
			{
				// no shadows, the light still
				QueueOnRenderThread([api, constants = Constants(state, {}, view->frame, *sun, *level)] { api->SetSun(constants, nullptr); });
				state.bound = true;
				return;
			}
			auto cascades = FitSunCascades(*view, *sun, quality.resolution, state.leavesOut, state.kept.cascades);
			SunMoment now;
			now.view = *view;
			now.frame = state.frames;
			now.ground = GroundMeshesMade() + LiveMeshChanges();
			now.resets = api->DeviceResets();
			now.count = quality.cascades;
			now.leavesOut = state.leavesOut;
			now.leavesUnseen = state.leavesUnseen && state.wholeFrames <= 0;
			state.wholeFrames = std::max(0, state.wholeFrames - 1);
			const auto draw = state.kept.Choose(cascades, now);
			// nothing reads the cascades while they're drawn
			auto constants = Constants(state, cascades, view->frame, *sun, *level);
			constants.quality[0] = static_cast<float>(1.0 / quality.resolution);
			constants.quality[1] = static_cast<float>(quality.taps);
			constants.quality[2] = static_cast<float>(quality.cascades);
			constants.quality[3] = static_cast<float>(SunBlend * 0.5);
			state.drawn = quality.cascades;
			std::array<void*, SunCascades> textures;
			for (int c = 0; c < SunCascades; ++c)
				textures[static_cast<std::size_t>(c)] = state.deviceDepth[static_cast<std::size_t>(c)];
			QueueOnRenderThread([api, constants, textures] {
				// the device leaves the engine's shadow bias out of the last cascades it had. Without this the first ones get it
				api->SetSun(constants, textures[0] ? textures.data() : nullptr);
				api->SetSun(constants, nullptr);
			});
			// under the horizon there's no light to shadow. Debug view -1 draws the sun without shadows
			if (state.sunScale <= 0.0 || state.debugMode < 0.0f || quality.cascades == 0)
			{
				state.bound = true;
				state.cascades.reset();
				state.kept = {};
				return;
			}
			state.kept.Keep(cascades, draw, now);
			ProfileTimer timer(ProfilePart::SunCascades, std::count(draw.begin(), draw.begin() + quality.cascades, true));
			ProfileGpuTimer gpu(ProfilePart::GpuCascades);
			for (int c = 0; c < quality.cascades; ++c)
			{
				if (!draw[static_cast<std::size_t>(c)])
					continue;
				const auto& cascade = cascades[static_cast<std::size_t>(c)];
				const ShadowPass own(view->origin);
				state.leftOut = &state.kept.leftOut[static_cast<std::size_t>(c)];
				pass(cascade, state.dummy, state.depth[static_cast<std::size_t>(c)]);
				state.leftOut = nullptr;
			}
			state.cascades = cascades;
			if (textures[0])
			{
				QueueOnRenderThread([api, constants, textures] { api->SetSun(constants, textures.data()); });
				state.bound = true;
			}
		}
	}

	void RenderSunShadows(SunShadows& state, const SunView* view, const SunPass& pass)
	{
		last = &state;
		Render(state, view, pass);
		++state.frames;
	}

	std::pair<void*, IDirect3DTexture9*> MakeDepthTarget(const std::string& name, int side)
	{
		std::pair<void*, IDirect3DTexture9*> made{};
		auto* materials = HostNow().Materials();
		if (!materials)
			return made;
		HostNow().WatchTexturesMade(
			[&] {
				made.first = Virtual<CreateRenderTargetFn>(materials, CreateRenderTargetSlot)(materials, name.c_str(), side, side, SizeAsGiven, DepthFormat, NoDepth, TextureFlags, 0);
			},
			[&](void* seen) {
				auto* texture = static_cast<IDirect3DTexture9*>(seen);
				D3DSURFACE_DESC desc{};
				if (!made.second && SUCCEEDED(texture->GetLevelDesc(0, &desc)) && desc.Format == D3DFMT_D24S8)
				{
					texture->AddRef();
					made.second = texture;
				}
			});
		return made;
	}

	void* MakeNoColour(const std::string& name, int side)
	{
		auto* materials = HostNow().Materials();
		return materials ? Virtual<CreateRenderTargetFn>(materials, CreateRenderTargetSlot)(materials, name.c_str(), side, side, SizeAsGiven, NullFormat, NoDepth, TextureFlags, 0) :
						   nullptr;
	}

	ShadowPass::ShadowPass(const math::Vector3d& eye)
	{
		passEye = eye;
	}

	ShadowPass::~ShadowPass()
	{
		passEye.reset();
	}

	std::optional<math::Vector3d> SunShadowPassEye()
	{
		return passEye;
	}

	std::optional<world::SkyLight> CurrentSkyLight()
	{
		return last && last->sky ? std::optional(last->skyHere) : std::nullopt;
	}

	math::Vector3f LiveGroundLight()
	{
		if (!last || !last->sky || !last->sun)
			return {};
		return (last->skyHere.sky + last->sunlight * std::max(-last->sun->z, 0.0)).ToFloat();
	}

	std::optional<std::array<SunCascade, SunCascades>> CurrentSunCascades()
	{
		return last ? last->cascades : std::nullopt;
	}
}
