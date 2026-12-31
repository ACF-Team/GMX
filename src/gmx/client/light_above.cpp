#include "gmx/client/light_above.h"

#include "gmx/client/draw_host.h"
#include "gmx/client/render_thread.h"
#include "gmx/world/lamp_light.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <set>
#include <utility>

namespace gmx::client
{
	namespace
	{
		/// How far a view goes in a frame and is still the same one
		constexpr double NearView = 8192.0;
		/// Lamps on one switch in more squares than this change as one
		constexpr std::size_t MostChanges = 64;
		/// Nor are more lamps than this looked at one by one, when they come on one after the other
		constexpr std::size_t MostLamps = 256;

		/// What the views being drawn are lit by, one in the other
		std::vector<std::optional<GmxLampView>> litViews;

		void Give(const std::optional<GmxLampView>& view)
		{
			QueueOnRenderThread([view] {
				if (auto* api = HostNow().ShaderApi())
					api->SetLamps(view ? &*view : nullptr);
			});
		}

		/// By switch, the squares its lamps shine on
		std::vector<std::vector<GmxLightChange>> SquaresOf(const LightAbove::Lamps& lamps)
		{
			std::vector<std::vector<GmxLightChange>> around;
			for (const auto& cell : lamps.cells)
			{
				std::set<std::size_t> there;
				for (unsigned i = cell.first; i < cell.first + cell.count; ++i)
					there.insert(lamps.switches[lamps.lamps[i].what & 0xFFFFu]);
				for (const auto of : there)
				{
					around.resize(std::max(around.size(), of + 1));
					around[of].push_back({{cell.low[0] - cell.reach, cell.low[1] - cell.reach}, {cell.high[0] + cell.reach, cell.high[1] + cell.reach}, std::numeric_limits<int>::max()});
				}
			}
			for (auto& squares : around)
			{
				if (squares.size() <= MostChanges)
					continue;
				auto all = squares.front();
				for (const auto& square : squares)
				{
					for (int k = 0; k < 2; ++k)
					{
						all.low[k] = std::min(all.low[k], square.low[k]);
						all.high[k] = std::max(all.high[k], square.high[k]);
					}
				}
				squares = {all};
			}
			return around;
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
		amounts_.assign(lamps->kinds.size(), {1.0f, 1.0f});
		around_ = SquaresOf(*lamps);
		QueueOnRenderThread([lamps = std::move(lamps)] {
			if (auto* api = HostNow().ShaderApi())
			{
				api->SetLampList(lamps->kinds.data(), static_cast<int>(lamps->kinds.size()), lamps->lamps.data(), static_cast<int>(lamps->lamps.size()), lamps->cells.data(),
					static_cast<int>(lamps->cells.size()));
			}
		});
	}

	void LightAbove::Switch(std::span<const GmxLampAmount> switches)
	{
		if (!lamps_)
			return;
		const float all = HostNow().LampAmount();
		std::vector<GmxLightChange> changes;
		std::vector<bool> changed(switches.size());
		for (std::size_t k = 0; k < amounts_.size(); ++k)
		{
			const auto of = lamps_->switches[k];
			const GmxLampAmount now{switches[of].lit * all, switches[of].bright};
			if (amounts_[k].lit == now.lit && amounts_[k].bright == now.bright)
				continue;
			const auto before = std::exchange(amounts_[k], now);
			if (changed[of] || of >= around_.size())
				continue;
			changed[of] = true;
			// near the eye only round those that came on or went off, the rest as it comes
			const bool few = before.bright == now.bright && ChangesNear(of, std::min(before.lit, now.lit), std::max(before.lit, now.lit), changes);
			for (auto square : around_[of])
			{
				square.first = few ? GMX_LIGHT_FINE_SQUARES : 0;
				changes.push_back(square);
			}
		}
		if (std::ranges::find(changed, true) == changed.end())
			return;
		QueueOnRenderThread([now = amounts_, changes = std::move(changes)] {
			if (auto* api = HostNow().ShaderApi())
				api->SetLampAmounts(now.data(), static_cast<int>(now.size()), changes.data(), static_cast<int>(changes.size()));
		});
	}

	bool LightAbove::ChangesNear(std::size_t of, float from, float to, std::vector<GmxLightChange>& changes) const
	{
		const auto before = changes.size();
		if (!seen_)
			return false;
		constexpr double around = GMX_LIGHT_FINE_REACH + world::LampReach;
		const auto& cells = lamps_->cells;
		for (auto cell = std::ranges::partition_point(cells, [&](const GmxLampCell& c) { return c.high[1] < eye_.y - around; }); cell != cells.end() && cell->low[1] <= eye_.y + around; ++cell)
		{
			if (cell->low[0] > eye_.x + around || cell->high[0] < eye_.x - around)
				continue;
			for (unsigned i = cell->first; i < cell->first + cell->count; ++i)
			{
				const auto& lamp = lamps_->lamps[i];
				// lamps.vert's
				const float number = (static_cast<float>(lamp.what >> 16) + 0.5f) / 65536.0f;
				const auto kind = lamp.what & 0xFFFFu;
				if (number < from || number >= to || lamps_->switches[kind] != of)
					continue;
				if (changes.size() == before + MostLamps)
				{
					changes.resize(before);
					return false;
				}
				const double reach = lamps_->kinds[kind].fadeTo;
				changes.push_back({{lamp.x - reach, lamp.y - reach}, {lamp.x + reach, lamp.y + reach}, GMX_LIGHT_FINE_SQUARES, 0});
			}
		}
		return true;
	}

	bool LightAbove::Gives(const std::vector<GmxGlowLight>& lights)
	{
		return std::ranges::any_of(lights, [](const GmxGlowLight& light) {
			float most = 0.0f;
			for (std::size_t i = 0; i < 3; ++i)
				most = std::max(most, light.tint[i] * light.mean[i]);
			return light.reach > 0.0f && light.amount > 0.0f && most > 0.0f;
		});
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
		glows_ = !walls_.empty() && Gives(lights_);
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
		float lamps = 0.0f;
		for (const auto& amount : amounts_)
			lamps = std::max(lamps, amount.lit * amount.bright);
		const float glow = glows_ ? HostNow().GlowLight() : 0.0f;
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
		Set(GmxLampView{{eye.x, eye.y, eye.z}, {frame.x, frame.y, frame.z}, unit, lamps, lamps_ && lamps_->streets, glow, moves});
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
