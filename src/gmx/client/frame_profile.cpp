#include "gmx/client/frame_profile.h"

#include "gmx/client/draw_host.h"
#include "gmx/client/render_thread.h"
#include "gmx/log.h"
#include "shaderapi/gmx_shaderapi.h"

#include <array>
#include <atomic>
#include <algorithm>
#include <chrono>
#include <format>
#include <map>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace gmx::client
{
	namespace
	{
		using Clock = std::chrono::steady_clock;
		constexpr auto Parts = static_cast<std::size_t>(ProfilePart::Count);
		constexpr std::array<const char*, Parts> Names = {"ground meshes made", "world meshes made", "sweep meshes made", "meshes", "ground", "props", "prop quadtree", "props chosen",
			"prop models", "impostors", "impostors made", "decals and shadows", "lights", "detail sprites", "water", "water drawn", "sun cascades", "LOD node triangles", "tile triangles", "sweep triangles",
			"ground nodes", "ground triangles", "GPU frame", "GPU ground", "GPU meshes", "GPU props", "GPU sun cascades", "GPU culling", "GPU seen", "GPU newly seen", "GPU plants", "GPU atmospheres", "GPU clouds", "GPU water", "draws", "rendering scopes",
			"layout changes", "submits"};
		/// The GPU parts, in GmxGpuFrame::parts' order
		constexpr ProfilePart FirstGpuPart = ProfilePart::GpuGround;
		constexpr int GpuParts = static_cast<int>(ProfilePart::GpuWater) - static_cast<int>(FirstGpuPart) + 1;
		static_assert(GpuParts == GMX_GPU_PARTS && GpuParts == GMX_GPU_WATER + 1);

		struct Totals
		{
			std::array<double, Parts> milliseconds{};
			std::array<long long, Parts> counts{};

			void Add(const Totals& other)
			{
				for (std::size_t p = 0; p < Parts; ++p)
				{
					milliseconds[p] += other.milliseconds[p];
					counts[p] += other.counts[p];
				}
			}
		};

		struct State
		{
			std::mutex mutex;
			std::atomic<bool> on = false;
			std::array<std::atomic<bool>, Parts> skipped{};
			Clock::time_point until;
			Clock::time_point since;
			Clock::time_point lastFrame;
			bool haveLast = false;
			/// This frame's, this second's and the slowest frame's this second
			Totals frame;
			Totals second;
			Totals worst;
			double frameSum = 0.0;
			double worstFrame = 0.0;
			long long frames = 0;
			/// The GPU's passes this second, in a frame's order
			std::vector<std::pair<std::string, std::pair<double, long long>>> passes;
			long long passFrames = 0;
		};

		State& Current()
		{
			static State state;
			return state;
		}

		double Milliseconds(Clock::duration duration)
		{
			return std::chrono::duration<double, std::milli>(duration).count();
		}

		void Write(State& state)
		{
			double frames = static_cast<double>(state.frames);
			Log::Info("profile: {:.2f} ms a frame over {} frames, the slowest {:.2f} ms", state.frameSum / frames, state.frames, state.worstFrame);
			for (std::size_t p = 0; p < Parts; ++p)
			{
				Log::Info("profile:   {}: {:.2f} ms and {:.1f} a frame, in the slowest {:.2f} ms and {}", Names[p], state.second.milliseconds[p] / frames,
					static_cast<double>(state.second.counts[p]) / frames, state.worst.milliseconds[p], state.worst.counts[p]);
			}
			for (const auto& [name, sum] : state.passes)
			{
				Log::Info("profile:   pass {}: {:.3f} ms, {:.0f} draws", name, sum.first / static_cast<double>(state.passFrames),
					static_cast<double>(sum.second) / static_cast<double>(state.passFrames));
			}
			state.passes.clear();
			state.passFrames = 0;
		}
	}

	bool Profiling()
	{
		return Current().on.load(std::memory_order_relaxed);
	}

	bool ProfileSkips(ProfilePart part)
	{
		return Current().skipped[static_cast<std::size_t>(part)].load(std::memory_order_relaxed);
	}

	void ProfileAdd(ProfilePart part, double milliseconds, long long count)
	{
		if (!Profiling())
			return;
		auto& state = Current();
		std::scoped_lock lock(state.mutex);
		state.frame.milliseconds[static_cast<std::size_t>(part)] += milliseconds;
		state.frame.counts[static_cast<std::size_t>(part)] += count;
	}

	void StartProfile(int seconds, std::span<const std::string> skips)
	{
		auto& state = Current();
		if (state.on)
			return;
		std::string words;
		bool shaders = false;
		for (const auto& word : skips)
		{
			words += " " + word;
			if (word == "nomeshes")
				state.skipped[static_cast<std::size_t>(ProfilePart::Meshes)] = true;
			else if (word == "noground")
				state.skipped[static_cast<std::size_t>(ProfilePart::Ground)] = true;
			else if (word == "noprops")
				state.skipped[static_cast<std::size_t>(ProfilePart::Props)] = true;
			else if (word == "shaders")
				shaders = true;
		}
		std::scoped_lock lock(state.mutex);
		state.frame = state.second = state.worst = {};
		state.frameSum = state.worstFrame = 0.0;
		state.frames = 0;
		state.haveLast = false;
		state.since = Clock::now();
		state.until = state.since + std::chrono::seconds(seconds);
		state.on = true;
		if (auto* api = HostNow().ShaderApi())
			api->GpuTiming(true, shaders);
		Log::Info("profile: started for {} s{}", seconds, words);
		HostNow().LogDeviceMemory();
	}

	void ProfileFrame()
	{
		auto& state = Current();
		auto now = Clock::now();
		if (!state.on)
			return;
		GmxGpuFrame gpu{};
		auto* api = HostNow().ShaderApi();
		bool gpuDone = api && api->GpuFrameDone(gpu);
		std::scoped_lock lock(state.mutex);
		if (gpuDone)
		{
			auto add = [&](ProfilePart part, double milliseconds, long long count) {
				state.frame.milliseconds[static_cast<std::size_t>(part)] += milliseconds;
				state.frame.counts[static_cast<std::size_t>(part)] += count;
			};
			add(ProfilePart::GpuFrame, gpu.frame, 0);
			std::array<GmxGpuPass, 384> passes;
			const int count = api->GpuPasses(passes.data(), static_cast<int>(passes.size()));
			++state.passFrames;
			std::map<std::string, int> seen;
			for (int i = 0; i < count; ++i)
			{
				// the third of the same name goes with the third of other frames
				const auto name = std::format("{} #{}", passes[static_cast<std::size_t>(i)].name, ++seen[passes[static_cast<std::size_t>(i)].name]);
				auto found = std::ranges::find(state.passes, name, &decltype(state.passes)::value_type::first);
				if (found == state.passes.end())
					found = state.passes.emplace(state.passes.end(), name, std::pair{0.0, 0ll});
				found->second.first += passes[static_cast<std::size_t>(i)].ms;
				found->second.second += passes[static_cast<std::size_t>(i)].draws;
			}
			for (int p = 0; p < GpuParts; ++p)
				add(static_cast<ProfilePart>(static_cast<int>(FirstGpuPart) + p), gpu.parts[p], 0);
			add(ProfilePart::Draws, 0.0, gpu.draws);
			add(ProfilePart::RenderingScopes, 0.0, gpu.scopes);
			add(ProfilePart::LayoutChanges, 0.0, gpu.transitions);
			add(ProfilePart::Submits, 0.0, gpu.submits);
		}
		if (state.haveLast)
		{
			double frame = Milliseconds(now - state.lastFrame);
			state.frameSum += frame;
			++state.frames;
			state.second.Add(state.frame);
			if (frame > state.worstFrame)
			{
				state.worstFrame = frame;
				state.worst = state.frame;
			}
		}
		state.frame = {};
		state.lastFrame = now;
		state.haveLast = true;
		if (now - state.since >= std::chrono::seconds(1) && state.frames > 0)
		{
			Write(state);
			state.second = state.worst = {};
			state.frameSum = state.worstFrame = 0.0;
			state.frames = 0;
			state.since = now;
		}
		if (now >= state.until)
		{
			state.on = false;
			for (auto& skipped : state.skipped)
				skipped = false;
			if (api)
				api->GpuTiming(false, false);
			Log::Info("profile: stopped");
		}
	}

	ProfileTimer::ProfileTimer(ProfilePart part, long long count)
		: count(count), part_(part), on_(Profiling()), started_(on_ ? Clock::now().time_since_epoch().count() : 0)
	{
	}

	ProfileTimer::~ProfileTimer()
	{
		if (on_)
			ProfileAdd(part_, Milliseconds(Clock::duration(Clock::now().time_since_epoch().count() - started_)), count);
	}

	ProfileGpuTimer::ProfileGpuTimer(ProfilePart part)
	{
		int index = static_cast<int>(part) - static_cast<int>(FirstGpuPart);
		auto* api = HostNow().ShaderApi();
		if (!Profiling() || !api || index < 0 || index >= GpuParts)
			return;
		if (QueueOnRenderThread([api, index] { api->GpuTimer(index, false); }))
			part_ = index;
	}

	ProfileGpuTimer::~ProfileGpuTimer()
	{
		if (part_ < 0)
			return;
		auto* api = HostNow().ShaderApi();
		QueueOnRenderThread([api, index = part_] { api->GpuTimer(index, true); });
	}
}
