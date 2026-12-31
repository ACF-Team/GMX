#include "gmx/client/sun_shadows_patch.h"

#include "gmx/client/air.h"
#include "gmx/client/draw_host.h"
#include "gmx/client/exposure_patch.h"
#include "gmx/client/level_renderer.h"
#include "gmx/client/light_above.h"
#include "gmx/client/model_lighting_patch.h"
#include "gmx/client/render_thread.h"
#include "gmx/client/sun_shadow_sites.h"
#include "gmx/client/sun_shadows.h"
#include "gmx/engine/double_queries.h"
#include "gmx/hooking/detour.h"
#include "gmx/level/level.h"
#include "gmx/level/level_trace.h"
#include "gmx/log.h"
#include "gmx/lua/addon_fixes.h"
#include "gmx/platform/module.h"
#include "gmx/platform/process.h"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory>
#include <mutex>
#include <numbers>
#include <thread>
#include <utility>
#include <vector>
#include <windows.h>
#include <d3d9.h>

namespace gmx::client
{
	namespace
	{
		/// CONTENTS_SOLID
		constexpr std::uint32_t Solid = 1;

		/// The check's grid, a side
		constexpr int CheckGrid = 64;
		/// A texel's depth and the trace's agree within this, plus the texel's slope across the ground
		constexpr double CheckTolerance = 4.0;
		/// Frames the cascades have everything in after a view that isn't the main one looked at them
		constexpr int WholeFrames = 120;

		using RenderViewFn = void (*)(void* self, const void* view, int clearFlags, int whatToDraw);
		using Push3DViewFn = void (*)(void* self, const void* view, int flags, void* target, void* frustum, void* depth);
		using Push3DViewNoDepthFn = void (*)(void* self, const void* view, int flags, void* target, void* frustum);
		using DrawOpaqueRangeFn = void (*)(std::byte* begin, std::byte* end, int depthMode);
		using UpdateShadowDepthTextureFn = bool (*)(void* view, void* renderTarget, void* depthTexture, const void* setup);
		/// The map's env_sun, a C_Sun, null without one
		using GetSunFn = std::byte* (*)();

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
			std::optional<Detour> rangeDetour;
			DrawOpaqueRangeFn drawOpaqueRange = nullptr;
			std::vector<Detour> pushDetours;
			Push3DViewFn push3DView = nullptr;
			Push3DViewNoDepthFn push3DViewNoDepth = nullptr;
			std::size_t entrySize = 0;
			int castTypeSlot = 0;
			int boundsSlot = 0;
			/// Unset, invisible entities cast
			std::optional<int> blendSlot;
			int unknownSlot = 0;
			int entitySlot = 0;
			/// m_fEffects, from the renderable. Unset, lua::SunCasterEffect does nothing
			std::optional<std::ptrdiff_t> effects;
			/// A shadow map of GMX's own is being drawn
			bool casting = false;
			/// and nothing but the world casts in it
			bool onlyWorld = false;
			/// Changes when what casts in it moves, 0 for nothing there
			std::uint64_t movers = 0;
			void* view = nullptr;
			/// The view being drawn. Lua can open another inside of it
			const void* drawing = nullptr;
			int updateSlot = 0;
			SunShadows sun;
			std::mutex mutex;
			std::shared_ptr<Readback> readback;
			/// gmx_sunview.request's readback of the view, and what it was drawn from
			std::shared_ptr<ViewReadback> viewReadback;
		};

		State& Current()
		{
			static State state;
			return state;
		}

		struct
		{
			GetSunFn get = nullptr;
			/// Where C_Sun keeps m_vDirection
			std::ptrdiff_t direction = 0;
		} sunInfo;
		/// gpGlobals
		std::byte* const* clientGlobals = nullptr;

		/// A D24S8 texel's depth. Cards without the format keep a float, whose top byte is only 0 next to nothing
		float DepthOf(std::uint32_t texel)
		{
			return texel >> 24 ? std::bit_cast<float>(texel) : static_cast<float>(texel / 16777215.0);
		}

		template <class Fn>
		Fn Virtual(void* object, int slot)
		{
			return (*static_cast<Fn* const*>(object))[slot];
		}

		/// The view's half angles' tangents, across and up: fov is CViewSetup's, horizontal at the view's aspect
		std::pair<double, double> HalfTangents(const ViewSetupFields& view)
		{
			double aspect = view.aspectRatio > 0.0f ? view.aspectRatio : (view.height > 0 ? static_cast<double>(view.width) / view.height : 1.0);
			double across = std::tan(view.fov * std::numbers::pi / 360.0);
			return {across, across / aspect};
		}

		/// gmx_sunkeys.request: "follows daycycle timeofday" in place of light_environment's
		void ReadSunKeysRequest(SunShadows& state)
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
		void ReadSunOverride(SunShadows& state)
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

		void ReadDebugMode(SunShadows& state)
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

		void RequestCheck(const SunShadows& state)
		{
			if (state.frames % 30 != 0 || !state.cascades || !state.deviceDepth[0])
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
									out[static_cast<std::size_t>(y) * side + static_cast<std::size_t>(x)] = DepthOf(row[x]);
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

		void TakeCheck(State& patch)
		{
			std::shared_ptr<Readback> readback;
			{
				std::scoped_lock lock(patch.mutex);
				readback = std::move(patch.readback);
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
			// the view's right and up: SunBasis with the view's own forward has no roll either
			SunBasis(forward, angles, right, up);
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
						if (towards.fraction * Reach > SunCasterReach)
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
				litBlocked, beyondReach, SunCasterReach, farCaster);
			for (const auto& example : examples)
				Log::Info("sun shadows: view check:   {}", example);
		}

		void RequestViewCheck(const SunShadows& state, const void* mainView)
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

		void TakeViewCheck(State& patch)
		{
			const auto& state = patch.sun;
			std::shared_ptr<ViewReadback> readback;
			{
				std::scoped_lock lock(patch.mutex);
				readback = std::move(patch.viewReadback);
			}
			auto level = level::CurrentLevel();
			if (!readback || !readback->done || readback->red.empty() || !level || !state.cascades)
				return;
			auto sun = state.sun;
			if (sun)
				std::thread([level, readback, sun = *sun, cascades = *state.cascades] { CheckView(level, *readback, sun, cascades); }).detach();
		}

		/// Whether the cascade that's drawn doesn't need an entity
		bool LeavesOut(const State& patch, const SunLeftOut& leftOut, void* renderable, const math::Vector3d& frame)
		{
			math::Vector3f low, high;
			Virtual<void (*)(void*, math::Vector3f&, math::Vector3f&)>(renderable, patch.boundsSlot)(renderable, low, high);
			const auto half = (math::Vector3d(high) - math::Vector3d(low)) * 0.5;
			return leftOut.LeavesOut(math::Vector3d(low) + half + frame, half);
		}

		bool SunCaster(const State& patch, void* renderable)
		{
			if (!patch.effects)
				return false;
			auto* unknown = Virtual<void* (*)(void*)>(renderable, patch.unknownSlot)(renderable);
			if (!unknown || !Virtual<void* (*)(void*)>(unknown, patch.entitySlot)(unknown))
				return false;
			std::uint32_t effects;
			std::memcpy(&effects, static_cast<const std::byte*>(renderable) + *patch.effects, sizeof(effects));
			return (effects & lua::SunCasterEffect) != 0;
		}

		/// Entities without a shadow (Entity:DrawShadow(false), EF_NOSHADOW) have none from the sun, unless they're
		/// marked with lua::SunCasterEffect. Invisible ones don't either: Source leaves them out of the main view, but not
		/// out of a shadow map
		bool Casts(const State& patch, void* renderable)
		{
			if (patch.blendSlot && Virtual<std::uint8_t (*)(void*)>(renderable, *patch.blendSlot)(renderable) == 0)
				return false;
			return Virtual<int (*)(void*)>(renderable, patch.castTypeSlot)(renderable) != 0 || SunCaster(patch, renderable);
		}

		/// Where something is and how much room it takes, which turning changes too, as a number
		std::uint64_t PoseOf(const State& patch, void* renderable, const math::Vector3d& frame)
		{
			math::Vector3f low, high;
			Virtual<void (*)(void*, math::Vector3f&, math::Vector3f&)>(renderable, patch.boundsSlot)(renderable, low, high);
			std::uint64_t pose = reinterpret_cast<std::uintptr_t>(renderable);
			for (const double part : {low.x + frame.x, low.y + frame.y, low.z + frame.z, high.x + frame.x, high.y + frame.y, high.z + frame.z})
				pose = (pose ^ static_cast<std::uint64_t>(std::llround(part * 8.0))) * 0x9E3779B97F4A7C15ull;
			return pose | 1;
		}

		void DrawOpaqueRangeHook(std::byte* begin, std::byte* end, int depthMode)
		{
			auto& patch = Current();
			if (patch.casting)
			{
				const auto* leftOut = patch.sun.leftOut;
				const auto frame = engine::ClientFrame().value_or(math::Vector3d{});
				for (auto* entry = begin; entry < end; entry += patch.entrySize)
				{
					auto*& renderable = *reinterpret_cast<void**>(entry);
					if (!renderable)
						continue;
					if (patch.onlyWorld || !Casts(patch, renderable) || (leftOut && LeavesOut(patch, *leftOut, renderable, frame)))
						renderable = nullptr;
					else
						patch.movers += PoseOf(patch, renderable, frame);
				}
			}
			patch.drawOpaqueRange(begin, end, depthMode);
		}

		std::expected<void, std::string> HookOpaqueRange(State& state, const ModuleImage& image)
		{
			auto function = sites::DrawOpaqueRange.Resolve(image);
			if (!function)
				return std::unexpected(function.error());
			auto size = sites::RenderableEntrySize.Get();
			if (!size)
				return std::unexpected(size.error());
			auto slot = sites::ShadowCastTypeSlot.Get();
			if (!slot)
				return std::unexpected(slot.error());
			auto bounds = sites::RenderBoundsSlot.Get();
			if (!bounds)
				return std::unexpected(bounds.error());
			auto detour = Detour::Create(reinterpret_cast<void*>(function->Address()), reinterpret_cast<void*>(&DrawOpaqueRangeHook));
			if (!detour)
				return std::unexpected(detour.error());
			state.entrySize = *size;
			state.castTypeSlot = *slot;
			state.boundsSlot = *bounds;
			state.drawOpaqueRange = detour->Original<DrawOpaqueRangeFn>();
			if (auto enabled = detour->Enable(); !enabled)
				return enabled;
			state.rangeDetour = std::move(*detour);
			state.sun.leavesOut = true;
			if (auto blend = sites::FxBlend.Resolve(image))
				state.blendSlot = sites::FxBlendSlot;
			else
				Log::Warning("sun shadows: invisible entities have one: {}", blend.error());
			auto unknown = sites::ClientUnknownSlot.Get();
			auto entity = sites::BaseEntitySlot.Get();
			auto effects = sites::EntityShadowCastType.Resolve(image).and_then([](const auto& site) { return site.template Capture<std::int32_t>("effects"); });
			if (unknown && entity && effects)
			{
				state.unknownSlot = *unknown;
				state.entitySlot = *entity;
				state.effects = *effects;
			}
			else
				Log::Warning("sun shadows: Prop2Mesh has none: {}", !effects ? effects.error() : !unknown ? unknown.error() : entity.error());
			return {};
		}

		SunView SunViewOf(const ViewSetupFields& fields, const math::Vector3d& frame)
		{
			auto [tanAcross, tanUp] = HalfTangents(fields);
			return {{fields.origin[0], fields.origin[1], fields.origin[2]}, frame, {fields.angles[0], fields.angles[1], fields.angles[2]}, tanAcross, tanUp};
		}

		/// What a shadow map of GMX's own has, by the engine's own pass for a flashlight's. mainView: what else its view is like
		void DrawShadowMap(State& patch, const void* mainView, const math::Vector3d& frame, const SunCascade& cascade, void* target, void* depth)
		{
			alignas(16) std::byte setup[ViewSetupCopy];
			std::memcpy(setup, mainView, sizeof(setup));
			ViewSetupFields shadow;
			std::memcpy(&shadow, mainView, sizeof(shadow));
			shadow.x = shadow.unscaledX = shadow.y = shadow.unscaledY = 0;
			shadow.width = shadow.unscaledWidth = shadow.height = shadow.unscaledHeight = cascade.resolution;
			shadow.stereoEye = 0;
			shadow.ortho = cascade.spread <= 0.0;
			shadow.orthoLeft = static_cast<float>(-cascade.extent);
			shadow.orthoTop = static_cast<float>(-cascade.extent);
			shadow.orthoRight = static_cast<float>(cascade.extent);
			shadow.orthoBottom = static_cast<float>(cascade.extent);
			shadow.fov = shadow.fovViewmodel = shadow.ortho ? 90.0f : static_cast<float>(std::atan(cascade.spread) * 360.0 / std::numbers::pi);
			auto origin = (cascade.origin - frame).ToFloat();
			shadow.origin[0] = origin.x;
			shadow.origin[1] = origin.y;
			shadow.origin[2] = origin.z;
			math::Vector3d right, up;
			SunBasis(cascade.forward, shadow.angles, right, up);
			shadow.zNear = shadow.zNearViewmodel = static_cast<float>(cascade.zNear);
			shadow.zFar = shadow.zFarViewmodel = static_cast<float>(cascade.zFar);
			shadow.renderToSubrectOfLargerScreen = false;
			shadow.aspectRatio = 1.0f;
			shadow.offCenter = false;
			shadow.doBloomAndToneMapping = false;
			shadow.cacheFullSceneState = false;
			shadow.viewToProjectionOverride = false;
			std::memcpy(setup, &shadow, sizeof(shadow));
			patch.casting = true;
			Virtual<UpdateShadowDepthTextureFn>(patch.view, patch.updateSlot)(patch.view, target, depth, setup);
			patch.casting = false;
		}

		void Render(State& patch, const void* mainView)
		{
			auto frame = engine::ClientFrame();
			if (!frame)
				return RenderSunShadows(patch.sun, nullptr, {});
			ViewSetupFields fields;
			std::memcpy(&fields, mainView, sizeof(fields));
			const auto view = SunViewOf(fields, *frame);
			RenderSunShadows(patch.sun, &view, [&](const SunCascade& cascade, void* target, void* depth) { DrawShadowMap(patch, mainView, *frame, cascade, target, depth); });
		}

		void RenderLamps(State& patch, const void* mainView)
		{
			const auto frame = engine::ClientFrame();
			// without the hook nothing tells what moves apart from what doesn't
			if (!frame || !patch.rangeDetour)
				return;
			ViewSetupFields fields;
			std::memcpy(&fields, mainView, sizeof(fields));
			DrawLampShadows(SunViewOf(fields, *frame), [&](const SunCascade& from, bool moves, void* target, void* depth) {
				patch.onlyWorld = !moves;
				patch.movers = 0;
				DrawShadowMap(patch, mainView, *frame, from, target, depth);
				patch.onlyWorld = false;
				return patch.movers;
			});
		}

		/// A monitor or a mirror in the view looks elsewhere, and the cascades may not have what's there
		void BeforeView(const void* setup)
		{
			auto& patch = Current();
			if (patch.casting || !patch.drawing || !patch.sun.leavesUnseen)
				return;
			ViewSetupFields view, main;
			std::memcpy(&view, setup, sizeof(view));
			std::memcpy(&main, patch.drawing, sizeof(main));
			const bool usual = !view.ortho && !view.offCenter && !view.viewToProjectionOverride;
			// the hands have the main view's eye and a field of view of their own
			if (usual && std::equal(std::begin(view.origin), std::end(view.origin), main.origin) && std::equal(std::begin(view.angles), std::end(view.angles), main.angles))
				return;
			if (usual && patch.sun.kept.Show(SunViewOf(view, engine::ClientFrame().value_or(math::Vector3d{}))))
				return;
			const bool drawn = patch.sun.wholeFrames > 0;
			patch.sun.wholeFrames = WholeFrames;
			if (!drawn)
				Render(patch, patch.drawing);
		}

		void Push3DViewHook(void* self, const void* view, int flags, void* target, void* frustum, void* depth)
		{
			// a flashlight's depth has nothing to do with the sun
			if (!depth)
				BeforeView(view);
			Current().push3DView(self, view, flags, target, frustum, depth);
		}

		void Push3DViewNoDepthHook(void* self, const void* view, int flags, void* target, void* frustum)
		{
			BeforeView(view);
			Current().push3DViewNoDepth(self, view, flags, target, frustum);
		}

		/// Without them the cascades have what the main view doesn't see too
		std::expected<void, std::string> HookViews(State& state)
		{
			auto engine = platform::FindLoadedModule("engine.dll");
			if (!engine)
				return std::unexpected("no engine.dll");
			for (auto [site, hook] : {std::pair{&sites::Push3DView, reinterpret_cast<void*>(&Push3DViewHook)},
					 {&sites::Push3DViewNoDepth, reinterpret_cast<void*>(&Push3DViewNoDepthHook)}})
			{
				auto function = site->Resolve(*engine);
				if (!function)
					return std::unexpected(function.error());
				auto detour = Detour::Create(reinterpret_cast<void*>(function->Address()), hook);
				if (!detour)
					return std::unexpected(detour.error());
				state.pushDetours.push_back(std::move(*detour));
			}
			state.push3DView = state.pushDetours[0].Original<Push3DViewFn>();
			state.push3DViewNoDepth = state.pushDetours[1].Original<Push3DViewNoDepthFn>();
			for (auto& detour : state.pushDetours)
			{
				if (auto enabled = detour.Enable(); !enabled)
					return enabled;
			}
			state.sun.leavesUnseen = true;
			return {};
		}

		void RenderViewHook(void* self, const void* view, int clearFlags, int whatToDraw)
		{
			static int viewDepth = 0;
			const bool mainView = viewDepth == 0;
			++viewDepth;
			struct DepthGuard
			{
				~DepthGuard() { --viewDepth; }
			} depthGuard;

			auto& patch = Current();
			auto& state = patch.sun;
			patch.view = self;
			TakeCheck(patch);
			ReadDebugMode(state);
			ReadSunOverride(state);
			ViewSetupFields fields;
			std::memcpy(&fields, view, sizeof(fields));
			// for the views drawn in this one too: water's reflections, monitors and what Lua draws
			BeginAir({fields.origin[0], fields.origin[1], fields.origin[2]}, engine::ClientFrame().value_or(math::Vector3d{}));
			BeginLitView();
			Render(patch, view);
			if (mainView)
			{
				RenderLamps(patch, view);
				UpdateModelLighting();
				ExposureView({fields.angles[0], fields.angles[1], fields.angles[2]}, fields.fov);
			}
			RequestCheck(state);
			TakeViewCheck(patch);
			const auto* around = std::exchange(patch.drawing, view);
			patch.original(self, view, clearFlags, whatToDraw);
			patch.drawing = around;
			EndLitView();
			EndAir();
			// what's left of the view around this one needs its own again
			if (around)
				Render(patch, around);
			RequestViewCheck(state, view);
		}
	}

	std::expected<void, std::string> SunShadowsPatch::Apply(const ModuleImage& image)
	{
		if (!HasDrawHost())
			return std::unexpected("the client frame patch didn't apply");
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
		if (auto hooked = HookOpaqueRange(state, image); !hooked)
			Log::Warning("sun shadows: entities without a shadow have one: {}", hooked.error());
		else if (auto views = HookViews(state); !views)
		{
			state.pushDetours.clear();
			Log::Warning("sun shadows: drawn whole: {}", views.error());
		}
		// without them the sun stays where the map puts it
		if (auto info = sites::SunInfo.Resolve(image))
		{
			auto getSun = info->Capture<std::uintptr_t>("getSun");
			auto direction = info->Capture<std::int32_t>("direction");
			if (getSun && direction)
			{
				sunInfo.get = reinterpret_cast<GetSunFn>(*getSun);
				sunInfo.direction = *direction;
			}
		}
		else
			Log::Warning("sun shadows: no env_sun to follow: {}", info.error());
		if (auto time = sites::CurTime.Resolve(image))
		{
			if (auto at = time->Capture<std::uintptr_t>("globals"))
				clientGlobals = reinterpret_cast<std::byte* const*>(*at);
		}
		else
			Log::Warning("sun shadows: no day cycle: {}", time.error());
		return {};
	}

	std::optional<double> ClientTime()
	{
		if (!clientGlobals || !*clientGlobals)
			return std::nullopt;
		double now = 0.0;
		std::memcpy(&now, *clientGlobals + 0x10, sizeof(now));
		return now;
	}

	std::optional<math::Vector3d> EnvSunDirection()
	{
		auto* sun = sunInfo.get ? sunInfo.get() : nullptr;
		if (!sun)
			return std::nullopt;
		float way[3];
		std::memcpy(way, sun + sunInfo.direction, sizeof(way));
		return math::Vector3d{way[0], way[1], way[2]};
	}
}
