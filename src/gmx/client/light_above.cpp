#include "gmx/client/light_above.h"

#include "gmx/client/draw_host.h"
#include "gmx/client/render_thread.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <utility>

namespace gmx::client
{
	namespace
	{
		/// How far a view goes in a frame and is still the same one
		constexpr double NearView = 8192.0;
		/// How finely the lamps of a group come on
		constexpr double AmountSteps = 64.0;

		/// What the views being drawn are lit by, one in the other
		std::vector<std::optional<GmxLampView>> litViews;

		void Give(const std::optional<GmxLampView>& view)
		{
			QueueOnRenderThread([view] {
				if (auto* api = HostNow().ShaderApi())
					api->SetLamps(view ? &*view : nullptr);
			});
		}

		void Set(const std::optional<GmxLampView>& view)
		{
			if (view || litViews.back())
				Give(view);
			litViews.back() = view;
		}
	}

	LightAbove::~LightAbove()
	{
		if (lamps_)
			SetLamps(std::make_shared<const Lamps>());
		if (!walls_.empty())
			SetWalls({}, {}, {});
	}

	void LightAbove::SetLamps(std::shared_ptr<const Lamps> lamps)
	{
		lamps_ = lamps->lamps.empty() ? nullptr : lamps;
		amounts_.clear();
		QueueOnRenderThread([lamps = std::move(lamps)] {
			if (auto* api = HostNow().ShaderApi())
			{
				api->SetLampList(lamps->kinds.data(), static_cast<int>(lamps->kinds.size()), lamps->lamps.data(), static_cast<int>(lamps->lamps.size()), lamps->cells.data(),
					static_cast<int>(lamps->cells.size()));
			}
		});
	}

	std::span<const float> LightAbove::Amounts()
	{
		if (!lamps_)
			return {};
		std::vector<float> now(lamps_->kinds.size(), HostNow().LampAmount());
		for (std::size_t k = 0; k < now.size(); ++k)
		{
			const auto& group = lamps_->groups[k];
			// their light on the ground is made again for each step
			if (const auto value = group.empty() ? std::nullopt : HostNow().NamedValue(group))
				now[k] = static_cast<float>(std::round(std::clamp(now[k] * *value, 0.0, 1.0) * AmountSteps) / AmountSteps);
		}
		if (now != amounts_)
		{
			amounts_ = now;
			QueueOnRenderThread([now = std::move(now)] {
				if (auto* api = HostNow().ShaderApi())
					api->SetLampAmounts(now.data(), static_cast<int>(now.size()));
			});
		}
		return amounts_;
	}

	void LightAbove::SetWalls(std::vector<Walls> walls, std::vector<GmxGlowLight> lights, std::vector<GmxLightChange> changes)
	{
		auto same = [](const Walls& a, const Walls& b) { return a.walls.walls == b.walls.walls && a.first == b.first; };
		if (lights.size() != lights_.size() || std::memcmp(lights.data(), lights_.data(), lights.size() * sizeof(GmxGlowLight)) != 0)
		{
			constexpr double most = std::numeric_limits<double>::max();
			changes = {{{-most, -most}, {most, most}, std::numeric_limits<int>::max()}};
		}
		if (changes.empty() && std::ranges::equal(walls, walls_, same))
			return;
		std::vector<GmxGlowWalls> given;
		for (const auto& of : walls)
			given.push_back(of.walls);
		walls_ = walls;
		lights_ = lights;
		// their squares' tables stay until they're through
		QueueOnRenderThread([given = std::move(given), held = std::move(walls), lights = std::move(lights), changes = std::move(changes)] {
			if (auto* api = HostNow().ShaderApi())
			{
				api->SetGlowWalls(lights.data(), static_cast<int>(lights.size()), given.data(), static_cast<int>(given.size()), changes.data(), static_cast<int>(changes.size()));
			}
		});
	}

	void LightAbove::Light(const math::Vector3d& eye, const math::Vector3d& frame, float unit, std::uint64_t frameCount, bool water)
	{
		if (litViews.empty())
			return;
		const auto amounts = Amounts();
		const float lamps = amounts.empty() ? 0.0f : std::ranges::max(amounts), glow = walls_.empty() ? 0.0f : HostNow().GlowLight();
		if (lamps <= 0.0f && glow <= 0.0f)
		{
			Set(std::nullopt);
			return;
		}
		// a camera far off has the wider squares of the player's
		const bool moves = !water && (!seen_ || std::hypot(eye.x - eye_.x, eye.y - eye_.y) < NearView || frameCount > *seen_ + 1);
		if (moves)
		{
			eye_ = eye;
			seen_ = frameCount;
		}
		Set(GmxLampView{{eye.x, eye.y, eye.z}, {frame.x, frame.y, frame.z}, unit, lamps, glow, moves});
	}

	void BeginLitView()
	{
		const bool lit = !litViews.empty() && litViews.back();
		litViews.emplace_back();
		if (lit)
			Give(std::nullopt);
	}

	void EndLitView()
	{
		if (litViews.empty())
			return;
		const bool lit = litViews.back().has_value();
		litViews.pop_back();
		const auto around = litViews.empty() ? std::nullopt : litViews.back();
		if (lit || around)
			Give(around);
	}
}
