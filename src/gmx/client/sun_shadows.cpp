#include "gmx/client/sun_shadows.h"

#include "gmx/client/frame_profile.h"
#include "gmx/client/level_renderer.h"
#include "gmx/client/render_thread.h"
#include "gmx/client/sun_shadow_sites.h"
#include "gmx/engine/double_queries.h"
#include "gmx/hooking/detour.h"
#include "gmx/level/level.h"
#include "gmx/level/level_trace.h"
#include "gmx/log.h"
#include "gmx/platform/d3d9_device_patch.h"
#include "gmx/platform/module.h"
#include "gmx/platform/process.h"
#include "gmx/platform/shader_api_patch.h"
#include "gmx/world/keyvalue_text.h"
#include "gmx/world/sun_path.h"
#include "shaderapi/gmx_shaderapi.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <format>
#include <map>
#include <memory>
#include <mutex>
#include <numbers>
#include <thread>
#include <vector>
#include <windows.h>
#include <d3d9.h>

namespace gmx::client
{
	namespace
	{
		constexpr const char* MaterialSystemVersion = "VMaterialSystem080";
		/// IMaterialSystem::CreateNamedRenderTargetTextureEx (level_renderer_sites.h)
		constexpr int CreateRenderTargetSlot = 85;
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
		/// CONTENTS_SOLID
		constexpr std::uint32_t Solid = 1;

		/// Where each cascade's slice of the view ends, along its forward axis
		constexpr std::array<double, SunCascades> SliceEnds = {2048.0, 12288.0, 73728.0, 524288.0};
		/// How far up the sun a cascade reaches past its sphere, for what casts into it from above
		constexpr double CasterReach = 65536.0;
		/// Frames the last cascade is kept for at least while the ground it has is loading
		constexpr std::uint64_t FarFrames = 30;

		/// The check's grid, a side
		constexpr int CheckGrid = 64;
		/// A texel's depth and the trace's agree within this, plus the texel's slope across the ground
		constexpr double CheckTolerance = 4.0;

		using RenderViewFn = void (*)(void* self, const void* view, int clearFlags, int whatToDraw);
		using UpdateShadowDepthTextureFn = bool (*)(void* view, void* renderTarget, void* depthTexture, const void* setup);
		using CreateInterfaceFn = void* (*)(const char* name, int* code);
		/// The map's env_sun, a C_Sun, null without one
		using GetSunFn = std::byte* (*)();

		/// light_environment's GMX keys
		struct SunKeys
		{
			/// sunfollowsenvsun: the sun goes the way env_sun points, which the Sun Editor turns
			bool followsEnvSun = true;
			/// daycycle: minutes for a whole day, 0 for a sun that stays
			double dayCycle = 0.0;
			/// timeofday: the hour the day cycle starts at
			double timeOfDay = 12.0;
		};

		struct Readback
		{
			std::array<SunCascade, SunCascades> cascades;
			math::Vector3d frame;
			std::array<std::vector<float>, SunCascades> depth;
			/// A point the check also looks up in each cascade, from the request
			std::optional<math::Vector3d> probe;
			/// The cascades drawn, the first ones
			int drawn = SunCascades;
			bool done = false;
		};

		/// The view as the visibility debug view drew it, read back, with the view it was drawn from
		struct ViewReadback
		{
			ViewSetupFields view{};
			math::Vector3d frame;
			int width = 0;
			int height = 0;
			std::vector<std::uint8_t> red;
			/// The cascades drawn, the first ones
			int drawn = SunCascades;
			bool done = false;
		};

		struct State
		{
			std::optional<Detour> detour;
			RenderViewFn original = nullptr;
			void* view = nullptr;
			int updateSlot = 0;
			void* materials = nullptr;
			void* dummy = nullptr;
			std::array<void*, SunCascades> depth{};
			/// The depth textures on the device, for reading back
			std::array<IDirect3DTexture9*, SunCascades> deviceDepth{};
			bool made = false;
			bool failed = false;
			/// The resolution those are, and the others made, kept for going back to
			int resolution = 0;
			struct Targets
			{
				void* dummy = nullptr;
				std::array<void*, SunCascades> depth{};
				std::array<IDirect3DTexture9*, SunCascades> deviceDepth{};
				bool made = false;
				bool failed = false;
			};
			std::map<int, Targets> otherTargets;
			bool noSunLogged = false;
			std::optional<math::Vector3d> passEye;
			std::optional<std::array<SunCascade, SunCascades>> cascades;
			int frames = 0;
			std::mutex mutex;
			std::shared_ptr<Readback> readback;
			/// gmx_sundebug.request's mode
			float debugMode = 0.0f;
			/// The shader API has the cascades to read
			bool bound = false;
			/// gmx_sundir.request's sun, which the map's own gives way to
			std::optional<math::Vector3d> sunOverride;
			/// gmx_sunview.request's readback of the view, and what it was drawn from
			std::shared_ptr<struct ViewReadback> viewReadback;

			GetSunFn getSun = nullptr;
			/// Where C_Sun keeps m_vDirection
			std::ptrdiff_t sunDirection = 0;
			/// gpGlobals
			std::byte* const* globals = nullptr;
			/// The level the keys were read for
			const level::Level* keysLevel = nullptr;
			SunKeys keys;
			/// The cascades the quality draws
			int drawn = SunCascades;
			/// This frame's sun, the way its light goes, and how much of its light is left above the horizon
			std::optional<math::Vector3d> sun;
			double sunScale = 1.0;
			/// The sun's light now, and the sky's on a map that's lit live
			math::Vector3d sunlight;
			std::optional<world::SkyLight> sky;
			/// The day cycle's hour, while there's one
			std::optional<double> sunHour;
			/// The cascades as last drawn, which the textures hold
			std::array<std::optional<SunCascade>, SunCascades> kept;
			/// The eye the last cascade was fitted to
			math::Vector3d farEye;
			/// GroundMeshesMade and frames when it was drawn
			std::uint64_t farGround = 0, farFrame = 0;
			/// The device resets when they were drawn: a reset loses what the textures held
			int keptResets = 0;
		};

		State& Current()
		{
			static State state;
			return state;
		}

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

		/// This frame's sun: gmx_sundir.request's, else the day cycle's, else env_sun's, else the map's light_environment
		void UpdateSun(State& state, const level::Level& level)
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
			if (state.keys.dayCycle > 0.0 && state.globals && *state.globals)
			{
				double now = 0.0;
				std::memcpy(&now, *state.globals + 0x10, sizeof(now));
				double hour = state.keys.timeOfDay + now / (state.keys.dayCycle * 60.0) * 24.0;
				state.sunHour = std::fmod(hour, 24.0);
				auto toward = math::Normalized(world::DayCycleSun(-*state.sun, *state.sunHour));
				state.sun = -toward;
				state.sunScale = world::SunBrightness(toward.z);
				return;
			}
			auto* sun = state.keys.followsEnvSun && state.getSun ? state.getSun() : nullptr;
			if (!sun)
				return;
			float way[3];
			std::memcpy(way, sun + state.sunDirection, sizeof(way));
			math::Vector3d toward{way[0], way[1], way[2]};
			if (math::Length(toward) > 0.5)
			{
				state.sun = -math::Normalized(toward);
				state.sunScale = world::SunBrightness(-state.sun->z);
			}
		}

		/// The light of the sun UpdateSun found and of the sky around it
		void UpdateLight(State& state, const level::Level& level)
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
			if (level.light.live)
				state.sky = world::SkyLightOf(ambient, -*mapSun, -*state.sun, state.sunlight);
		}

		std::optional<math::Vector3d> Sun(const State& state)
		{
			return state.sun;
		}

		/// gmx_sunkeys.request: "follows daycycle timeofday" in place of light_environment's
		void ReadSunKeysRequest(State& state)
		{
			auto request = platform::ThisModulePath().replace_filename("gmx_sunkeys.request");
			std::error_code error;
			if (!std::filesystem::exists(request, error))
				return;
			SunKeys keys;
			double follows = 1.0;
			bool read = false;
			{
				std::ifstream in(request);
				read = static_cast<bool>(in >> follows >> keys.dayCycle >> keys.timeOfDay);
			}
			std::filesystem::remove(request, error);
			if (!read || !state.keysLevel)
				return;
			keys.followsEnvSun = follows != 0.0;
			state.keys = keys;
			Log::Info("sun shadows: keys from the request: follows env_sun {}, day cycle {} minutes from hour {}", keys.followsEnvSun ? "yes" : "no",
				keys.dayCycle, keys.timeOfDay);
		}

		/// gmx_sundir.request: the sun's elevation and azimuth, in degrees, in place of the map's
		void ReadSunOverride(State& state)
		{
			if (state.frames % 30 != 7)
				return;
			ReadSunKeysRequest(state);
			auto request = platform::ThisModulePath().replace_filename("gmx_sundir.request");
			std::error_code error;
			if (!std::filesystem::exists(request, error))
				return;
			double elevation = 0.0, azimuth = 0.0;
			bool read = false;
			{
				std::ifstream in(request);
				read = static_cast<bool>(in >> elevation >> azimuth);
			}
			std::filesystem::remove(request, error);
			if (!read)
			{
				state.sunOverride.reset();
				Log::Info("sun shadows: the map's own sun");
				return;
			}
			double e = elevation * std::numbers::pi / 180.0, a = azimuth * std::numbers::pi / 180.0;
			state.sunOverride = -math::Vector3d{std::cos(e) * std::cos(a), std::cos(e) * std::sin(a), std::sin(e)};
			Log::Info("sun shadows: the sun at {:.1f} degrees up, {:.1f} degrees round", elevation, azimuth);
		}

		void* Materials()
		{
			auto module = platform::FindLoadedModule("materialsystem.dll");
			auto create = module ? reinterpret_cast<CreateInterfaceFn>(platform::FindExport(*module, "CreateInterface")) : nullptr;
			return create ? create(MaterialSystemVersion, nullptr) : nullptr;
		}

		bool MakeTextures(State& state, int resolution)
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
			if (state.made || state.failed)
				return state.made;
			state.failed = true;
			state.materials = Materials();
			if (!state.materials)
				return false;
			auto create = Virtual<void* (*)(void*, const char*, int, int, int, int, int, unsigned, unsigned)>(state.materials, CreateRenderTargetSlot);
			state.dummy = create(state.materials, std::format("_rt_gmx_sun_dummy_{}", resolution).c_str(), resolution, resolution, SizeAsGiven, NullFormat,
				NoDepth, TextureFlags, 0);
			for (int c = 0; c < SunCascades; ++c)
			{
				auto name = std::format("_rt_gmx_sun_{}_{}", resolution, c);
				platform::WatchTexturesMade(
					[&] {
						state.depth[c] = create(state.materials, name.c_str(), resolution, resolution, SizeAsGiven, DepthFormat, NoDepth, TextureFlags, 0);
					},
					[&](void* seen) {
						auto* texture = static_cast<IDirect3DTexture9*>(seen);
						D3DSURFACE_DESC desc{};
						if (!state.deviceDepth[c] && SUCCEEDED(texture->GetLevelDesc(0, &desc)) && desc.Format == D3DFMT_D24S8)
						{
							texture->AddRef();
							state.deviceDepth[c] = texture;
						}
					});
				if (!state.depth[c])
					return false;
			}
			if (!state.dummy)
				return false;
			state.failed = false;
			state.made = true;
			Log::Info("sun shadows: {} cascades of {}x{}{}", SunCascades, resolution, resolution,
				state.deviceDepth[0] ? "" : ", their device textures weren't seen, so they can't be checked");
			return true;
		}

		/// Source's AngleVectors with no roll, from a forward axis
		void Basis(const math::Vector3d& forward, float angles[3], math::Vector3d& right, math::Vector3d& up)
		{
			double pitch = std::atan2(-forward.z, std::hypot(forward.x, forward.y));
			double yaw = std::atan2(forward.y, forward.x);
			angles[0] = static_cast<float>(pitch * 180.0 / std::numbers::pi);
			angles[1] = static_cast<float>(yaw * 180.0 / std::numbers::pi);
			angles[2] = 0.0f;
			double sp = std::sin(pitch), cp = std::cos(pitch), sy = std::sin(yaw), cy = std::cos(yaw);
			right = {sy, -cy, 0.0};
			up = {sp * cy, sp * sy, cp};
		}

		/// The view's axes from its angles, as AngleVectors gives them
		math::Vector3d ViewForward(const float angles[3])
		{
			double pitch = angles[0] * std::numbers::pi / 180.0, yaw = angles[1] * std::numbers::pi / 180.0;
			return {std::cos(pitch) * std::cos(yaw), std::cos(pitch) * std::sin(yaw), -std::sin(pitch)};
		}

		/// The view's half angles' tangents, across and up: fov is CViewSetup's, horizontal at the view's aspect
		std::pair<double, double> HalfTangents(const ViewSetupFields& view)
		{
			double aspect = view.aspectRatio > 0.0f ? view.aspectRatio : (view.height > 0 ? static_cast<double>(view.width) / view.height : 1.0);
			double across = std::tan(view.fov * std::numbers::pi / 360.0);
			return {across, across / aspect};
		}

		std::array<SunCascade, SunCascades> FitCascades(const ViewSetupFields& view, const math::Vector3d& frame, const math::Vector3d& sun, int resolution)
		{
			std::array<SunCascade, SunCascades> cascades;
			math::Vector3d eye = math::Vector3d{view.origin[0], view.origin[1], view.origin[2]} + frame;
			math::Vector3d forward = ViewForward(view.angles);
			auto [tanAcross, tanUp] = HalfTangents(view);
			float angles[3];
			math::Vector3d right, up;
			Basis(sun, angles, right, up);
			double sliceNear = 0.0;
			for (int c = 0; c < SunCascades; ++c)
			{
				double sliceFar = SliceEnds[c];
				// the sphere round the slice: centred on the axis where the near and far corners are equally far
				double nearCorner2 = sliceNear * sliceNear * (tanAcross * tanAcross + tanUp * tanUp);
				double farCorner2 = sliceFar * sliceFar * (tanAcross * tanAcross + tanUp * tanUp);
				double centre = std::clamp((sliceFar * sliceFar + farCorner2 - sliceNear * sliceNear - nearCorner2) / (2.0 * (sliceFar - sliceNear)), sliceNear,
					sliceFar);
				double radius = std::sqrt(std::max((sliceFar - centre) * (sliceFar - centre) + farCorner2, (centre - sliceNear) * (centre - sliceNear) + nearCorner2));
				// the last one round the eye, all ways, so turning doesn't move it
				if (c == SunCascades - 1)
				{
					centre = 0.0;
					radius = sliceFar;
				}
				// whole units, so the texel stays the same size
				radius = std::ceil(radius);
				auto middle = eye + forward * centre;
				double texel = 2.0 * radius / resolution;
				double across = math::Dot(middle, right), along = math::Dot(middle, up);
				middle += right * (std::floor(across / texel) * texel - across) + up * (std::floor(along / texel) * texel - along);
				auto& cascade = cascades[static_cast<std::size_t>(c)];
				cascade.forward = sun;
				cascade.right = right;
				cascade.up = up;
				cascade.extent = radius;
				cascade.zNear = 1.0;
				cascade.zFar = CasterReach + 2.0 * radius;
				cascade.origin = middle - sun * (CasterReach + radius);
				cascade.sliceNear = sliceNear;
				cascade.sliceFar = sliceFar;
				cascade.resolution = resolution;
				cascade.texel = texel;
				sliceNear = sliceFar;
			}
			return cascades;
		}

		/// The shaders' constants for cascades seen from the frame
		GmxSunConstants Constants(const State& state, const std::array<SunCascade, SunCascades>& cascades, const math::Vector3d& frame,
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
			return constants;
		}

		void ReadDebugMode(State& state)
		{
			if (state.frames % 30 != 0)
				return;
			auto request = platform::ThisModulePath().replace_filename("gmx_sundebug.request");
			std::error_code error;
			if (!std::filesystem::exists(request, error))
				return;
			int mode = 0;
			{
				std::ifstream in(request);
				in >> mode;
			}
			std::filesystem::remove(request, error);
			state.debugMode = static_cast<float>(mode);
			Log::Info("sun shadows: debug view {}", mode);
		}

		/// Nothing reads the cascades without a GMX level to render them for
		void Unbind(State& state)
		{
			if (!state.bound)
				return;
			state.bound = false;
			state.sky.reset();
			state.kept = {};
			auto* api = platform::ShaderApi();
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

		void Render(State& state, const void* mainView)
		{
			auto level = level::CurrentLevel();
			auto frame = engine::ClientFrame();
			// a baked map's lightmaps have the sun: its cascades are only for the debug views
			if (!level || !frame || !platform::VulkanRenderer() || (level->world.lighting != gmxmap::Realtime && state.debugMode == 0.0f))
				return Unbind(state);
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
			auto* api = platform::ShaderApi();
			auto quality = Quality(api->SunQuality());
			if (!state.view || !MakeTextures(state, quality.resolution))
			{
				// no shadows, the light still
				QueueOnRenderThread([api, constants = Constants(state, {}, *frame, *sun, *level)] { api->SetSun(constants, nullptr); });
				state.bound = true;
				return;
			}
			ViewSetupFields fields;
			std::memcpy(&fields, mainView, sizeof(fields));
			auto cascades = FitCascades(fields, *frame, *sun, quality.resolution);
			// the further ones are drawn every few frames, and between times kept as they were drawn: the second every other
			// frame, the third every fourth, the last when the eye moves a sixteenth of its reach or there's
			// finer ground than it had. Any of them when the sun turns a tenth of a degree
			auto eye = math::Vector3d{fields.origin[0], fields.origin[1], fields.origin[2]} + *frame;
			int resets = api->DeviceResets();
			const auto ground = GroundMeshesMade();
			const auto drawnFrame = static_cast<std::uint64_t>(state.frames);
			constexpr std::array<int, SunCascades> Every = {1, 2, 4, 0};
			std::array<bool, SunCascades> draw{};
			for (int c = 0; c < SunCascades; ++c)
			{
				auto& cascade = cascades[static_cast<std::size_t>(c)];
				const auto& kept = state.kept[static_cast<std::size_t>(c)];
				bool fresh = !kept || resets != state.keptResets || math::Dot(kept->forward, cascade.forward) < std::cos(0.1 * std::numbers::pi / 180.0);
				bool& now = draw[static_cast<std::size_t>(c)];
				now = Every[static_cast<std::size_t>(c)] > 0 ? fresh || (state.frames + c) % Every[static_cast<std::size_t>(c)] == 0
															: fresh || math::Distance(eye, state.farEye) > cascade.extent / 16.0 ||
																 (ground != state.farGround && drawnFrame - state.farFrame >= FarFrames);
				if (!now)
					cascade = *kept;
			}
			// nothing reads the cascades while they're drawn
			auto constants = Constants(state, cascades, *frame, *sun, *level);
			constants.quality[0] = static_cast<float>(1.0 / quality.resolution);
			constants.quality[1] = static_cast<float>(quality.taps);
			constants.quality[2] = static_cast<float>(quality.cascades);
			state.drawn = quality.cascades;
			QueueOnRenderThread([api, constants] { api->SetSun(constants, nullptr); });
			// under the horizon there's no light to shadow. Debug view -1 draws the sun without shadows
			if (state.sunScale <= 0.0 || state.debugMode < 0.0f || quality.cascades == 0)
			{
				state.bound = true;
				state.cascades.reset();
				state.kept = {};
				return;
			}
			for (int c = 0; c < SunCascades; ++c)
			{
				auto& kept = state.kept[static_cast<std::size_t>(c)];
				if (c >= quality.cascades)
					kept.reset();
				else if (draw[static_cast<std::size_t>(c)])
					kept = cascades[static_cast<std::size_t>(c)];
			}
			if (draw[SunCascades - 1])
			{
				state.farEye = eye;
				state.farGround = ground;
				state.farFrame = drawnFrame;
			}
			state.keptResets = resets;
			alignas(16) std::byte setup[ViewSetupCopy];
			ProfileTimer timer(ProfilePart::SunCascades, std::count(draw.begin(), draw.begin() + quality.cascades, true));
			ProfileGpuTimer gpu(ProfilePart::GpuCascades);
			for (int c = 0; c < quality.cascades; ++c)
			{
				if (!draw[static_cast<std::size_t>(c)])
					continue;
				const auto& cascade = cascades[static_cast<std::size_t>(c)];
				std::memcpy(setup, mainView, sizeof(setup));
				ViewSetupFields shadow = fields;
				shadow.x = shadow.unscaledX = shadow.y = shadow.unscaledY = 0;
				shadow.width = shadow.unscaledWidth = shadow.height = shadow.unscaledHeight = cascade.resolution;
				shadow.stereoEye = 0;
				shadow.ortho = true;
				shadow.orthoLeft = static_cast<float>(-cascade.extent);
				shadow.orthoTop = static_cast<float>(-cascade.extent);
				shadow.orthoRight = static_cast<float>(cascade.extent);
				shadow.orthoBottom = static_cast<float>(cascade.extent);
				shadow.fov = shadow.fovViewmodel = 90.0f;
				auto origin = (cascade.origin - *frame).ToFloat();
				shadow.origin[0] = origin.x;
				shadow.origin[1] = origin.y;
				shadow.origin[2] = origin.z;
				math::Vector3d right, up;
				Basis(cascade.forward, shadow.angles, right, up);
				shadow.zNear = shadow.zNearViewmodel = static_cast<float>(cascade.zNear);
				shadow.zFar = shadow.zFarViewmodel = static_cast<float>(cascade.zFar);
				shadow.renderToSubrectOfLargerScreen = false;
				shadow.aspectRatio = 1.0f;
				shadow.offCenter = false;
				shadow.doBloomAndToneMapping = false;
				shadow.cacheFullSceneState = false;
				shadow.viewToProjectionOverride = false;
				std::memcpy(setup, &shadow, sizeof(shadow));
				state.passEye = math::Vector3d{fields.origin[0], fields.origin[1], fields.origin[2]};
				Virtual<UpdateShadowDepthTextureFn>(state.view, state.updateSlot)(state.view, state.dummy, state.depth[static_cast<std::size_t>(c)], setup);
				state.passEye.reset();
			}
			state.cascades = cascades;
			std::array<void*, SunCascades> textures;
			for (int c = 0; c < SunCascades; ++c)
				textures[static_cast<std::size_t>(c)] = state.deviceDepth[static_cast<std::size_t>(c)];
			if (textures[0])
			{
				QueueOnRenderThread([api, constants, textures] { api->SetSun(constants, textures.data()); });
				state.bound = true;
			}
		}

		/// The cascades read back on the render thread, then traced on a thread of its own
		void Check(const std::shared_ptr<const level::Level>& level, const Readback& readback)
		{
			auto started = std::chrono::steady_clock::now();
			for (int c = 0; c < readback.drawn; ++c)
			{
				const auto& cascade = readback.cascades[static_cast<std::size_t>(c)];
				const auto& depth = readback.depth[static_cast<std::size_t>(c)];
				if (depth.empty())
				{
					Log::Error("sun shadows: check: cascade {} wasn't read back", c);
					continue;
				}
				double texel = cascade.texel;
				int side = cascade.resolution;
				double range = cascade.zFar - cascade.zNear;
				// the map's rows and columns against the cascade's axes: each way round, the one that agrees is how the view lays it out
				for (int flip = 0; flip < 4; ++flip)
				{
					int compared = 0, agreed = 0, missed = 0, extra = 0, open = 0;
					double sum = 0.0, worst = 0.0;
					std::vector<double> errors;
					for (int gy = 0; gy < CheckGrid; ++gy)
					{
						for (int gx = 0; gx < CheckGrid; ++gx)
						{
							int px = (gx * side + side / 2) / CheckGrid;
							int py = (gy * side + side / 2) / CheckGrid;
							double u = -cascade.extent + (px + 0.5) * texel;
							double v = cascade.extent - (py + 0.5) * texel;
							if (flip & 1)
								u = -u;
							if (flip & 2)
								v = -v;
							auto start = cascade.origin + cascade.right * u + cascade.up * v + cascade.forward * cascade.zNear;
							auto trace = level::Trace(*level, start, cascade.forward * range, {}, Solid);
							double stored = depth[static_cast<std::size_t>(py) * side + static_cast<std::size_t>(px)];
							bool storedHit = stored < 1.0;
							bool traced = trace.fraction < 1.0 && !trace.startSolid;
							if (!storedHit && !traced)
							{
								++open;
								continue;
							}
							if (!storedHit)
							{
								++missed;
								continue;
							}
							if (!traced)
							{
								++extra;
								continue;
							}
							double error = std::abs(stored * range - trace.fraction * range);
							// a sloped surface changes depth across the texel
							double slope = std::abs(math::Dot(trace.normal, cascade.forward));
							double allowed = CheckTolerance + texel * std::sqrt(std::max(0.0, 1.0 - slope * slope)) / std::max(slope, 0.05);
							++compared;
							sum += error;
							worst = std::max(worst, error);
							errors.push_back(error);
							if (error <= allowed)
								++agreed;
						}
					}
					std::ranges::sort(errors);
					double median = errors.empty() ? 0.0 : errors[errors.size() / 2];
					double p99 = errors.empty() ? 0.0 : errors[std::min(errors.size() - 1, errors.size() * 99 / 100)];
					Log::Info("sun shadows: check: cascade {} ({:.0f} units across, texel {:.2f}), columns {}, rows {}: {} texels compared, {} agree ({:.2f}%), "
							  "error mean {:.2f} median {:.2f} p99 {:.2f} worst {:.2f} units; {} drawn where the trace hits nothing, {} not drawn where it hits, {} "
							  "open both",
						c, 2.0 * cascade.extent, texel, flip & 1 ? "flipped" : "as is", flip & 2 ? "flipped" : "as is", compared, agreed,
						compared ? 100.0 * agreed / compared : 0.0, compared ? sum / compared : 0.0, median, p99, worst, extra, missed, open);
				}
			}
			if (readback.probe)
			{
				for (int c = 0; c < readback.drawn; ++c)
				{
					const auto& cascade = readback.cascades[static_cast<std::size_t>(c)];
					const auto& depth = readback.depth[static_cast<std::size_t>(c)];
					if (depth.empty())
						continue;
					double texel = cascade.texel;
					int side = cascade.resolution;
					double range = cascade.zFar - cascade.zNear;
					Log::Info("sun shadows: check: cascade {} origin {:.3f} {:.3f} {:.3f} right {:.6f} {:.6f} {:.6f} up {:.6f} {:.6f} {:.6f} forward {:.6f} {:.6f} {:.6f} extent {:.3f} near {:.3f} far {:.3f}",
						c, cascade.origin.x, cascade.origin.y, cascade.origin.z, cascade.right.x, cascade.right.y, cascade.right.z, cascade.up.x, cascade.up.y,
						cascade.up.z, cascade.forward.x, cascade.forward.y, cascade.forward.z, cascade.extent, cascade.zNear, cascade.zFar);
					auto offset = *readback.probe - cascade.origin;
					double u = math::Dot(offset, cascade.right), v = math::Dot(offset, cascade.up);
					double expected = math::Dot(offset, cascade.forward) - cascade.zNear;
					int px = static_cast<int>(std::floor((u + cascade.extent) / texel));
					int py = static_cast<int>(std::floor((cascade.extent - v) / texel));
					if (px < 0 || py < 0 || px >= side || py >= side)
						continue;
					double stored = depth[static_cast<std::size_t>(py) * side + static_cast<std::size_t>(px)] * range;
					auto start = cascade.origin + cascade.right * u + cascade.up * v + cascade.forward * cascade.zNear;
					auto trace = level::Trace(*level, start, cascade.forward * range, {}, Solid);
					Log::Info("sun shadows: check: probe in cascade {}: texel {} {}, stored {:.2f}, the point {:.2f}, the level {:.2f}", c, px, py, stored,
						expected, trace.fraction < 1.0 ? trace.fraction * range : -1.0);
				}
			}
			Log::Info("sun shadows: check took {:.1f} s", std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count());
		}

		void RequestCheck(State& state)
		{
			if (++state.frames % 30 != 0 || !state.cascades || !state.deviceDepth[0])
				return;
			auto request = platform::ThisModulePath().replace_filename("gmx_sunshadow.request");
			std::error_code error;
			if (!std::filesystem::exists(request, error))
				return;
			std::optional<math::Vector3d> probe;
			{
				std::ifstream in(request);
				double x = 0.0, y = 0.0, z = 0.0;
				if (in >> x >> y >> z)
					probe = math::Vector3d{x, y, z};
			}
			std::filesystem::remove(request, error);
			auto readback = std::make_shared<Readback>();
			readback->cascades = *state.cascades;
			readback->probe = probe;
			readback->drawn = state.drawn;
			readback->frame = engine::ClientFrame().value_or(math::Vector3d{});
			auto textures = state.deviceDepth;
			if (state.sun)
				Log::Info("sun shadows: check requested, the sun's light going {:.6f} {:.6f} {:.6f}, day cycle hour {}", state.sun->x, state.sun->y,
					state.sun->z, state.sunHour ? std::format("{:.4f}", *state.sunHour) : std::string("none"));
			else
				Log::Info("sun shadows: check requested");
			OnRenderThread([readback, textures](IDirect3DDevice9& device) {
				for (int c = 0; c < SunCascades; ++c)
				{
					int side = readback->cascades[static_cast<std::size_t>(c)].resolution;
					IDirect3DSurface9* source = nullptr;
					IDirect3DSurface9* memory = nullptr;
					if (SUCCEEDED(textures[static_cast<std::size_t>(c)]->GetSurfaceLevel(0, &source)) &&
						SUCCEEDED(device.CreateOffscreenPlainSurface(side, side, D3DFMT_D24S8, D3DPOOL_SYSTEMMEM, &memory, nullptr)) &&
						SUCCEEDED(device.GetRenderTargetData(source, memory)))
					{
						D3DLOCKED_RECT locked{};
						if (SUCCEEDED(memory->LockRect(&locked, nullptr, D3DLOCK_READONLY)))
						{
							auto& out = readback->depth[static_cast<std::size_t>(c)];
							out.resize(static_cast<std::size_t>(side) * side);
							for (int y = 0; y < side; ++y)
							{
								const auto* row = reinterpret_cast<const std::uint32_t*>(static_cast<const std::byte*>(locked.pBits) + static_cast<std::size_t>(y) * locked.Pitch);
								for (int x = 0; x < side; ++x)
									out[static_cast<std::size_t>(y) * side + static_cast<std::size_t>(x)] = static_cast<float>((row[x] & 0xFFFFFF) / 16777215.0);
							}
							memory->UnlockRect();
						}
					}
					if (memory)
						memory->Release();
					if (source)
						source->Release();
				}
				std::scoped_lock lock(Current().mutex);
				readback->done = true;
				Current().readback = readback;
			});
		}

		void TakeCheck(State& state)
		{
			std::shared_ptr<Readback> readback;
			{
				std::scoped_lock lock(state.mutex);
				readback = std::move(state.readback);
			}
			auto level = level::CurrentLevel();
			if (readback && readback->done && level)
				std::thread([level, readback] { Check(level, *readback); }).detach();
		}

		/// For a grid of the view's pixels: the surface the pixel sees, traced from the eye, then whether the sun reaches it,
		/// traced towards the sun, against what the visibility debug view drew there
		void CheckView(const std::shared_ptr<const level::Level>& level, const ViewReadback& readback, const math::Vector3d& sun,
			const std::array<SunCascade, SunCascades>& cascades)
		{
			auto started = std::chrono::steady_clock::now();
			const auto& view = readback.view;
			auto eye = math::Vector3d{view.origin[0], view.origin[1], view.origin[2]} + readback.frame;
			auto forward = ViewForward(view.angles);
			float angles[3];
			math::Vector3d right, up;
			// the view's right and up: Basis with the view's own forward has no roll either
			Basis(forward, angles, right, up);
			auto [tanAcross, tanUp] = HalfTangents(view);
			auto toSun = -sun;
			constexpr int Across = 160, Down = 120;
			constexpr double Reach = 1048576.0;
			int sky = 0, beyond = 0, lit = 0, shadowed = 0, edge = 0, agree = 0, disagree = 0, nearEdge = 0, litBlocked = 0, beyondReach = 0, away = 0, close = 0;
			double farCaster = 0.0;
			std::array<int, SunCascades> cascadeAgree{}, cascadeDisagree{};
			std::vector<std::string> examples;
			for (int gy = 0; gy < Down; ++gy)
			{
				for (int gx = 0; gx < Across; ++gx)
				{
					int px = (gx * readback.width + readback.width / 2) / Across;
					int py = (gy * readback.height + readback.height / 2) / Down;
					double x = (px + 0.5) / readback.width * 2.0 - 1.0;
					double y = 1.0 - (py + 0.5) / readback.height * 2.0;
					auto ray = math::Normalized(forward + right * (x * tanAcross) + up * (y * tanUp));
					auto hit = level::Trace(*level, eye, ray * Reach, {}, Solid);
					if (hit.fraction >= 1.0 || hit.startSolid)
					{
						++sky;
						continue;
					}
					auto point = eye + ray * (Reach * hit.fraction);
					// only what a cascade covers
					if (math::Dot(point - eye, forward) > cascades[static_cast<std::size_t>(readback.drawn - 1)].sliceFar)
					{
						++beyond;
						continue;
					}
					auto sunHit = [&](const math::Vector3d& from) {
						auto t = level::Trace(*level, from + hit.normal * 0.5, toSun * Reach, {}, Solid);
						return t.fraction < 1.0 && !t.startSolid;
					};
					auto towards = level::Trace(*level, point + hit.normal * 0.5, toSun * Reach, {}, Solid);
					bool blocked = towards.fraction < 1.0 && !towards.startSolid;
					int at = 0;
					while (at + 1 < readback.drawn && math::Dot(point - eye, forward) > cascades[static_cast<std::size_t>(at)].sliceFar)
						++at;
					double texel = cascades[static_cast<std::size_t>(at)].texel;
					// a face turned from the sun gets none of it by its angle, whatever its shadow
					if (math::Dot(hit.normal, toSun) < 0.05)
					{
						++away;
						continue;
					}
					// shadowed by what's closer than the map resolves
					bool contact = blocked && towards.fraction * Reach < 3.0 * texel;
					double measured = readback.red[static_cast<std::size_t>(py) * readback.width + static_cast<std::size_t>(px)] / 255.0;
					if (measured > 0.85)
						++lit;
					else if (measured < 0.15)
						++shadowed;
					else
					{
						++edge;
						continue;
					}
					bool drawnLit = measured > 0.85;
					if (drawnLit != blocked)
					{
						++agree;
						++cascadeAgree[static_cast<std::size_t>(at)];
						continue;
					}
					++cascadeDisagree[static_cast<std::size_t>(at)];
					if (contact)
					{
						++close;
						continue;
					}
					// a texel either way along the surface: an edge there moves within the filter
					auto along = math::Normalized(math::Cross(hit.normal, std::abs(hit.normal.z) < 0.9 ? math::Vector3d{0, 0, 1} : math::Vector3d{1, 0, 0}));
					auto across = math::Cross(hit.normal, along);
					bool nearby = false;
					for (double step : {-2.0, 2.0})
					{
						nearby = nearby || sunHit(point + along * (step * texel)) != blocked || sunHit(point + across * (step * texel)) != blocked;
					}
					if (nearby)
					{
						++nearEdge;
						continue;
					}
					++disagree;
					if (drawnLit)
					{
						++litBlocked;
						farCaster = std::max(farCaster, towards.fraction * Reach);
						if (towards.fraction * Reach > CasterReach)
							++beyondReach;
					}
					if (examples.size() < 6)
						examples.push_back(std::format("pixel {} {} at {:.0f} {:.0f} {:.0f}, cascade {}, drawn {}, traced {}{}", px, py, point.x, point.y,
							point.z, at, drawnLit ? "lit" : "shadowed", blocked ? "shadowed" : "lit",
							blocked ? std::format(" by what's {:.0f} units towards the sun", towards.fraction * Reach) : std::string()));
				}
			}
			int decided = agree + disagree + nearEdge + close;
			Log::Info("sun shadows: view check: {} pixels: {} sky, {} past the cascades, {} facing away from the sun, {} drawn lit, {} drawn "
					  "shadowed, {} drawn in between; of the {} decided, {} agree with the traces ({:.2f}%), {} disagree within two texels of an edge, {} are shadowed by what's within three "
					  "texels, {} disagree elsewhere ({:.2f}%), in {:.1f} s",
				Across * Down, sky, beyond, away, lit, shadowed, edge, decided, agree, decided ? 100.0 * agree / decided : 0.0, nearEdge, close, disagree,
				decided ? 100.0 * disagree / decided : 0.0, std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count());
			for (int c = 0; c < SunCascades; ++c)
				Log::Info("sun shadows: view check:   cascade {}: {} agree, {} disagree", c, cascadeAgree[static_cast<std::size_t>(c)],
					cascadeDisagree[static_cast<std::size_t>(c)]);
			Log::Info("sun shadows: view check:   of the disagreements away from edges, {} are drawn lit where the trace is shadowed, {} of them by "
					  "something further towards the sun than the cascades reach ({:.0f}), the furthest {:.0f}",
				litBlocked, beyondReach, CasterReach, farCaster);
			for (const auto& example : examples)
				Log::Info("sun shadows: view check:   {}", example);
		}

		void RequestViewCheck(State& state, const void* mainView)
		{
			if (state.frames % 30 != 15 || !state.cascades)
				return;
			auto request = platform::ThisModulePath().replace_filename("gmx_sunview.request");
			std::error_code error;
			if (!std::filesystem::exists(request, error))
				return;
			std::filesystem::remove(request, error);
			auto readback = std::make_shared<ViewReadback>();
			std::memcpy(&readback->view, mainView, sizeof(readback->view));
			readback->frame = engine::ClientFrame().value_or(math::Vector3d{});
			readback->drawn = state.drawn;
			Log::Info("sun shadows: view check requested");
			OnRenderThread([readback](IDirect3DDevice9& device) {
				IDirect3DSurface9* back = nullptr;
				IDirect3DSurface9* memory = nullptr;
				D3DSURFACE_DESC desc{};
				if (SUCCEEDED(device.GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back)) && SUCCEEDED(back->GetDesc(&desc)) &&
					SUCCEEDED(device.CreateOffscreenPlainSurface(desc.Width, desc.Height, desc.Format, D3DPOOL_SYSTEMMEM, &memory, nullptr)) &&
					SUCCEEDED(device.GetRenderTargetData(back, memory)))
				{
					D3DLOCKED_RECT locked{};
					if (SUCCEEDED(memory->LockRect(&locked, nullptr, D3DLOCK_READONLY)))
					{
						readback->width = static_cast<int>(desc.Width);
						readback->height = static_cast<int>(desc.Height);
						readback->red.resize(static_cast<std::size_t>(desc.Width) * desc.Height);
						for (UINT y = 0; y < desc.Height; ++y)
						{
							const auto* row = static_cast<const std::uint8_t*>(locked.pBits) + static_cast<std::size_t>(y) * locked.Pitch;
							for (UINT x = 0; x < desc.Width; ++x)
								readback->red[static_cast<std::size_t>(y) * desc.Width + x] = row[x * 4 + 2];
						}
						memory->UnlockRect();
					}
				}
				if (memory)
					memory->Release();
				if (back)
					back->Release();
				std::scoped_lock lock(Current().mutex);
				readback->done = true;
				Current().viewReadback = readback;
			});
		}

		void TakeViewCheck(State& state)
		{
			std::shared_ptr<ViewReadback> readback;
			{
				std::scoped_lock lock(state.mutex);
				readback = std::move(state.viewReadback);
			}
			auto level = level::CurrentLevel();
			if (!readback || !readback->done || readback->red.empty() || !level || !state.cascades)
				return;
			auto sun = Sun(state);
			if (sun)
				std::thread([level, readback, sun = *sun, cascades = *state.cascades] { CheckView(level, *readback, sun, cascades); }).detach();
		}

		void RenderViewHook(void* self, const void* view, int clearFlags, int whatToDraw)
		{
			auto& state = Current();
			state.view = self;
			TakeCheck(state);
			ReadDebugMode(state);
			ReadSunOverride(state);
			Render(state, view);
			RequestCheck(state);
			TakeViewCheck(state);
			state.original(self, view, clearFlags, whatToDraw);
			RequestViewCheck(state, view);
		}
	}

	std::expected<void, std::string> SunShadowsPatch::Apply(const ModuleImage& image)
	{
		auto& state = Current();
		auto call = sites::UpdateShadowDepthCall.Resolve(image);
		if (!call)
			return std::unexpected(call.error());
		auto offset = call->Capture<std::int32_t>("offset");
		if (!offset)
			return std::unexpected(offset.error());
		state.updateSlot = *offset / static_cast<int>(sizeof(void*));
		auto function = sites::RenderView.Resolve(image);
		if (!function)
			return std::unexpected(function.error());
		auto detour = Detour::Create(reinterpret_cast<void*>(function->Address()), reinterpret_cast<void*>(&RenderViewHook));
		if (!detour)
			return std::unexpected(detour.error());
		state.original = detour->Original<RenderViewFn>();
		if (auto enabled = detour->Enable(); !enabled)
			return enabled;
		state.detour = std::move(*detour);
		// without them the sun stays where the map puts it
		if (auto info = sites::SunInfo.Resolve(image))
		{
			auto getSun = info->Capture<std::uintptr_t>("getSun");
			auto direction = info->Capture<std::int32_t>("direction");
			if (getSun && direction)
			{
				state.getSun = reinterpret_cast<GetSunFn>(*getSun);
				state.sunDirection = *direction;
			}
		}
		else
			Log::Warning("sun shadows: no env_sun to follow: {}", info.error());
		if (auto time = sites::CurTime.Resolve(image))
		{
			if (auto globals = time->Capture<std::uintptr_t>("globals"))
				state.globals = reinterpret_cast<std::byte* const*>(*globals);
		}
		else
			Log::Warning("sun shadows: no day cycle: {}", time.error());
		return {};
	}

	std::optional<math::Vector3d> SunShadowPassEye()
	{
		return Current().passEye;
	}

	std::optional<world::SkyLight> CurrentSkyLight()
	{
		return Current().sky;
	}

	math::Vector3f LiveGroundLight()
	{
		const auto& state = Current();
		if (!state.sky || !state.sun)
			return {};
		return (state.sky->sky + state.sunlight * std::max(-state.sun->z, 0.0)).ToFloat();
	}

	std::optional<std::array<SunCascade, SunCascades>> CurrentSunCascades()
	{
		return Current().cascades;
	}
}
