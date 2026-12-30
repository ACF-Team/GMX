#include "gmx/client/lamp_shadows.h"

#include "gmx/client/draw_host.h"
#include "gmx/client/frame_profile.h"
#include "gmx/client/render_thread.h"
#include "gmx/client/sun_shadows.h"
#include "gmx/log.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <tuple>
#include <utility>
#include <vector>

#include <windows.h>

#include <d3d9.h>

namespace gmx::client
{
	namespace
	{
		/// How many maps are drawn again for what stands still in a frame
		constexpr std::size_t MostStill = 1;
		/// and for what moves
		constexpr std::size_t MostMoves = 3;
		/// Milliseconds of the main thread's they may take a frame, on average: Lua draws an entity once more for each map it's in
		constexpr double Budget = 0.3;
		/// A lamp's own housing is this near to its light, in units
		constexpr double Housing = 32.0;

		/// How far a map goes, of how far the light does: it's a hundredth of its brightest there
		constexpr double Reaches = 0.7;

		SunCascade ViewFrom(const NearLamps& lamps, unsigned lamp, int side)
		{
			const auto& kind = lamps.KindOf(lamp);
			SunCascade view;
			view.origin = lamps.LightOf(lamp);
			view.forward = {0.0, 0.0, -1.0};
			float angles[3];
			SunBasis(view.forward, angles, view.right, view.up);
			view.spread = kind.reach * Reaches / kind.high;
			view.zNear = std::min(Housing, kind.high * 0.25);
			// the ground beside it can be lower
			view.zFar = kind.high * 2.5;
			view.resolution = side;
			view.texel = 2.0 * view.spread * kind.high / side;
			return view;
		}
	}

	LampShadows::LampShadows(std::shared_ptr<const LightAbove::Lamps> lamps) : near_(std::move(lamps)) {}

	LampShadows::~LampShadows()
	{
		if (given_)
		{
			QueueOnRenderThread([] {
				if (auto* api = HostNow().ShaderApi())
					api->SetLampShadows(nullptr, 0);
			});
		}
		if (device_)
			QueueOnRenderThread([device = device_] { device->Release(); });
	}

	bool LampShadows::MakeTarget(int side)
	{
		if (auto* api = HostNow().ShaderApi(); device_ && api->TextureLetGo(device_))
		{
			QueueOnRenderThread([device = std::exchange(device_, nullptr)] { device->Release(); });
			failed_ = false;
		}
		if (device_ || failed_)
			return device_ != nullptr;
		noColour_ = MakeNoColour("_rt_gmx_lamps_dummy", side);
		std::tie(depth_, device_) = MakeDepthTarget("_rt_gmx_lamps", side);
		failed_ = !noColour_ || !device_;
		if (failed_)
			Log::Warning("street lamps throw no shadows: no depth texture to draw them into");
		return !failed_;
	}

	void LampShadows::Give()
	{
		std::vector<GmxLampShadow> lamps(NearLamps::Most);
		for (std::size_t i = 0; i < lamps.size(); ++i)
		{
			const auto& place = near_.Places()[i];
			if (!place.lamp)
			{
				lamps[i].high = lamps[i].reach = 1.0f;
				continue;
			}
			const auto& kind = near_.KindOf(*place.lamp);
			const auto view = ViewFrom(near_, *place.lamp, 1);
			const double front = near_.FrontOf(*place.lamp);
			lamps[i] = {{view.origin.x, view.origin.y, view.origin.z}, kind.high, 0.2126f * kind.light[0] + 0.7152f * kind.light[1] + 0.0722f * kind.light[2], kind.reach,
				kind.back, {static_cast<float>(std::cos(front)), static_cast<float>(std::sin(front))}, place.shows, static_cast<float>(view.spread), static_cast<float>(view.zFar),
				near_.HeadOf(*place.lamp).size};
		}
		given_ = true;
		QueueOnRenderThread([lamps = std::move(lamps)] { HostNow().ShaderApi()->SetLampShadows(lamps.data(), static_cast<int>(lamps.size())); });
	}

	void LampShadows::Draw(const SunView& view, std::uint64_t world, const LampPass& pass)
	{
		auto* api = HostNow().ShaderApi();
		const auto now = std::chrono::steady_clock::now();
		const double seconds = std::chrono::duration<double>(now - std::exchange(last_, now)).count();
		++frame_;
		if (!api)
			return;
		const float amount = HostNow().LampAmount();
		const auto count = static_cast<std::size_t>(std::max(api->LampShadows(), 0));
		// what's in the maps is gone with the device
		if (const int resets = api->DeviceResets(); std::exchange(resets_, resets) != resets)
			near_.Forget();
		near_.Choose(view.origin + view.frame, amount, count, std::min(seconds, 0.1));
		if (std::ranges::none_of(near_.Places(), [](const NearLamps::Place& place) { return place.lamp.has_value(); }) || !MakeTarget(api->LampShadowSide()))
		{
			if (std::exchange(given_, false))
				QueueOnRenderThread([api] { api->SetLampShadows(nullptr, 0); });
			return;
		}
		ProfileTimer timer(ProfilePart::SunCascades, 0);
		ProfileGpuTimer gpu(ProfilePart::GpuCascades);
		auto draw = [&](std::size_t map, bool moves) {
			++timer.count;
			const auto began = std::chrono::steady_clock::now();
			const auto from = ViewFrom(near_, *near_.Places()[map].lamp, api->LampShadowSide());
			QueueOnRenderThread([api, device = device_] { api->BeginLampShadow(device); });
			std::uint64_t movers = 0;
			{
				// the world is only drawn into a shadow map of GMX's own
				std::optional<ShadowPass> own;
				if (!moves)
					own.emplace(view.origin);
				movers = pass(from, moves, noColour_, depth_);
			}
			// where nothing moved and nothing does, its map is as it was
			const int kept = moves && !movers && !near_.Places()[map].movers ? -1 : static_cast<int>(map);
			QueueOnRenderThread([api, kept, from, moves] { api->EndLampShadow(kept, static_cast<float>(from.zNear), static_cast<float>(from.zFar), moves); });
			left_ -= std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count();
			return movers;
		};
		left_ = std::min(left_ + Budget, 2.0 * Budget);
		std::optional<std::size_t> bare;
		if (left_ > 0.0)
		{
			for (const auto map : near_.StillToDraw(frame_, world, MostStill))
			{
				draw(map, false);
				near_.StillDrawn(map, frame_, world);
				bare = map;
			}
		}
		const SunWedge wedge(view);
		auto seen = [&](const math::Vector3d& light, double around) { return !wedge.Misses(light, {around, around, 0.0}, {}, 0.0); };
		for (const auto map : near_.MovesToDraw(frame_, MostMoves, seen))
		{
			// one that was just drawn without them would show it
			if (left_ > 0.0 || map == bare || near_.CantWait(map))
				near_.MovesDrawn(map, frame_, draw(map, true));
		}
		Give();
	}
}
