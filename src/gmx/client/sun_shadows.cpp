#include "gmx/client/sun_shadows.h"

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

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <format>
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
		/// CONTENTS_SOLID
		constexpr std::uint32_t Solid = 1;

		/// Where each cascade's slice of the view ends, along its forward axis
		constexpr std::array<double, SunCascades> SliceEnds = {2048.0, 12288.0, 73728.0};
		/// How far up the sun a cascade reaches past its sphere, for what casts into it from above
		constexpr double CasterReach = 65536.0;

		/// The check's grid, a side
		constexpr int CheckGrid = 64;
		/// A texel's depth and the trace's agree within this, plus the texel's slope across the ground
		constexpr double CheckTolerance = 4.0;

		using RenderViewFn = void (*)(void* self, const void* view, int clearFlags, int whatToDraw);
		using UpdateShadowDepthTextureFn = bool (*)(void* view, void* renderTarget, void* depthTexture, const void* setup);
		using CreateInterfaceFn = void* (*)(const char* name, int* code);

		struct Readback
		{
			std::array<SunCascade, SunCascades> cascades;
			math::Vector3d frame;
			std::array<std::vector<float>, SunCascades> depth;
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
			bool noSunLogged = false;
			std::optional<math::Vector3d> passEye;
			std::optional<std::array<SunCascade, SunCascades>> cascades;
			int frames = 0;
			std::mutex mutex;
			std::shared_ptr<Readback> readback;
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

		void* Materials()
		{
			auto module = platform::FindLoadedModule("materialsystem.dll");
			auto create = module ? reinterpret_cast<CreateInterfaceFn>(platform::FindExport(*module, "CreateInterface")) : nullptr;
			return create ? create(MaterialSystemVersion, nullptr) : nullptr;
		}

		bool MakeTextures(State& state)
		{
			if (state.made || state.failed)
				return state.made;
			state.failed = true;
			state.materials = Materials();
			if (!state.materials)
				return false;
			auto create = Virtual<void* (*)(void*, const char*, int, int, int, int, int, unsigned, unsigned)>(state.materials, CreateRenderTargetSlot);
			state.dummy = create(state.materials, "_rt_gmx_sun_dummy", SunCascadeResolution, SunCascadeResolution, SizeAsGiven, NullFormat, NoDepth,
				TextureFlags, 0);
			for (int c = 0; c < SunCascades; ++c)
			{
				auto name = std::format("_rt_gmx_sun_{}", c);
				platform::WatchTexturesMade(
					[&] {
						state.depth[c] = create(state.materials, name.c_str(), SunCascadeResolution, SunCascadeResolution, SizeAsGiven, DepthFormat, NoDepth,
							TextureFlags, 0);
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
			Log::Info("sun shadows: {} cascades of {}x{}{}", SunCascades, SunCascadeResolution, SunCascadeResolution,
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

		std::array<SunCascade, SunCascades> FitCascades(const ViewSetupFields& view, const math::Vector3d& frame, const math::Vector3d& sun)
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
				// whole units, so the texel stays the same size
				radius = std::ceil(radius);
				auto middle = eye + forward * centre;
				double texel = 2.0 * radius / SunCascadeResolution;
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
				sliceNear = sliceFar;
			}
			return cascades;
		}

		void Render(State& state, const void* mainView)
		{
			auto level = level::CurrentLevel();
			auto frame = engine::ClientFrame();
			if (!level || !frame || !platform::VulkanRenderer())
				return;
			auto sun = SunDirection(*level);
			if (!sun)
			{
				if (!state.noSunLogged)
					Log::Warning("sun shadows: the level has no sun among its {} world lights", level->light.worldLights.size());
				state.noSunLogged = true;
				return;
			}
			if (!state.view || !MakeTextures(state))
				return;
			ViewSetupFields fields;
			std::memcpy(&fields, mainView, sizeof(fields));
			auto cascades = FitCascades(fields, *frame, *sun);
			alignas(16) std::byte setup[ViewSetupCopy];
			for (int c = 0; c < SunCascades; ++c)
			{
				const auto& cascade = cascades[static_cast<std::size_t>(c)];
				std::memcpy(setup, mainView, sizeof(setup));
				ViewSetupFields shadow = fields;
				shadow.x = shadow.unscaledX = shadow.y = shadow.unscaledY = 0;
				shadow.width = shadow.unscaledWidth = shadow.height = shadow.unscaledHeight = SunCascadeResolution;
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
		}

		/// The cascades read back on the render thread, then traced on a thread of its own
		void Check(const std::shared_ptr<const level::Level>& level, const Readback& readback)
		{
			auto started = std::chrono::steady_clock::now();
			for (int c = 0; c < SunCascades; ++c)
			{
				const auto& cascade = readback.cascades[static_cast<std::size_t>(c)];
				const auto& depth = readback.depth[static_cast<std::size_t>(c)];
				if (depth.empty())
				{
					Log::Error("sun shadows: check: cascade {} wasn't read back", c);
					continue;
				}
				double texel = 2.0 * cascade.extent / SunCascadeResolution;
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
							int px = (gx * SunCascadeResolution + SunCascadeResolution / 2) / CheckGrid;
							int py = (gy * SunCascadeResolution + SunCascadeResolution / 2) / CheckGrid;
							double u = -cascade.extent + (px + 0.5) * texel;
							double v = cascade.extent - (py + 0.5) * texel;
							if (flip & 1)
								u = -u;
							if (flip & 2)
								v = -v;
							auto start = cascade.origin + cascade.right * u + cascade.up * v + cascade.forward * cascade.zNear;
							auto trace = level::Trace(*level, start, cascade.forward * range, {}, Solid);
							double stored = depth[static_cast<std::size_t>(py) * SunCascadeResolution + static_cast<std::size_t>(px)];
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
			std::filesystem::remove(request, error);
			auto readback = std::make_shared<Readback>();
			readback->cascades = *state.cascades;
			readback->frame = engine::ClientFrame().value_or(math::Vector3d{});
			auto textures = state.deviceDepth;
			Log::Info("sun shadows: check requested");
			OnRenderThread([readback, textures](IDirect3DDevice9& device) {
				for (int c = 0; c < SunCascades; ++c)
				{
					IDirect3DSurface9* source = nullptr;
					IDirect3DSurface9* memory = nullptr;
					if (SUCCEEDED(textures[static_cast<std::size_t>(c)]->GetSurfaceLevel(0, &source)) &&
						SUCCEEDED(device.CreateOffscreenPlainSurface(SunCascadeResolution, SunCascadeResolution, D3DFMT_D24S8, D3DPOOL_SYSTEMMEM, &memory, nullptr)) &&
						SUCCEEDED(device.GetRenderTargetData(source, memory)))
					{
						D3DLOCKED_RECT locked{};
						if (SUCCEEDED(memory->LockRect(&locked, nullptr, D3DLOCK_READONLY)))
						{
							auto& out = readback->depth[static_cast<std::size_t>(c)];
							out.resize(static_cast<std::size_t>(SunCascadeResolution) * SunCascadeResolution);
							for (int y = 0; y < SunCascadeResolution; ++y)
							{
								const auto* row = reinterpret_cast<const std::uint32_t*>(static_cast<const std::byte*>(locked.pBits) + static_cast<std::size_t>(y) * locked.Pitch);
								for (int x = 0; x < SunCascadeResolution; ++x)
									out[static_cast<std::size_t>(y) * SunCascadeResolution + static_cast<std::size_t>(x)] = static_cast<float>((row[x] & 0xFFFFFF) / 16777215.0);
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

		void RenderViewHook(void* self, const void* view, int clearFlags, int whatToDraw)
		{
			auto& state = Current();
			state.view = self;
			TakeCheck(state);
			Render(state, view);
			RequestCheck(state);
			state.original(self, view, clearFlags, whatToDraw);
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
		return {};
	}

	std::optional<math::Vector3d> SunShadowPassEye()
	{
		return Current().passEye;
	}

	std::optional<std::array<SunCascade, SunCascades>> CurrentSunCascades()
	{
		return Current().cascades;
	}
}
