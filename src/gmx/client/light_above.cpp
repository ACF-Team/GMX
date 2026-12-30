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
	}

	LightAbove::~LightAbove()
	{
		if (lamps_)
			SetLamps({});
		if (!walls_.empty())
			SetWalls({}, {}, {});
	}

	void LightAbove::SetLamps(Lamps lamps)
	{
		lamps_ = !lamps.lamps.empty();
		QueueOnRenderThread([lamps = std::move(lamps)] {
			if (auto* api = HostNow().ShaderApi())
			{
				api->SetLampList(lamps.kinds.data(), static_cast<int>(lamps.kinds.size()), lamps.lamps.data(), static_cast<int>(lamps.lamps.size()), lamps.cells.data(),
					static_cast<int>(lamps.cells.size()));
			}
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
		// their squares' tables stay until they're through
		QueueOnRenderThread([given = std::move(given), held = std::move(walls), lights = std::move(lights), changes = std::move(changes)] {
			if (auto* api = HostNow().ShaderApi())
			{
				api->SetGlowWalls(lights.data(), static_cast<int>(lights.size()), given.data(), static_cast<int>(given.size()), changes.data(), static_cast<int>(changes.size()));
			}
		});
	}

	LightAbove::Lighting::Lighting(LightAbove* light, const math::Vector3d& eye, const math::Vector3d& frame, float unit, std::uint64_t frameCount, bool water)
	{
		const float lamps = light && light->lamps_ ? HostNow().LampAmount() : 0.0f, glow = light && !light->walls_.empty() ? HostNow().GlowLight() : 0.0f;
		if (lamps <= 0.0f && glow <= 0.0f)
			return;
		// a camera far off has the wider squares of the player's
		const bool moves = !water && (!light->seen_ || std::hypot(eye.x - light->eye_.x, eye.y - light->eye_.y) < NearView || frameCount > *light->seen_ + 1);
		if (moves)
		{
			light->eye_ = eye;
			light->seen_ = frameCount;
		}
		const GmxLampView view{{eye.x, eye.y, eye.z}, {frame.x, frame.y, frame.z}, unit, lamps, glow, moves};
		set_ = QueueOnRenderThread([view] { HostNow().ShaderApi()->SetLamps(&view); });
	}

	LightAbove::Lighting::~Lighting()
	{
		if (set_)
			QueueOnRenderThread([] { HostNow().ShaderApi()->SetLamps(nullptr); });
	}
}
