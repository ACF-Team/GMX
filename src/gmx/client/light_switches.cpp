#include "gmx/client/light_switches.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace gmx::client
{
	GmxLampAmount LightSwitch::At(std::string_view style, float takes, double now)
	{
		if (style.empty())
			style = "m";
		const bool on = style.find_first_not_of('a') != std::string_view::npos;
		if (on)
		{
			const auto letter = static_cast<std::size_t>(std::fmod(std::max(now, 0.0) * 10.0, static_cast<double>(style.size())));
			bright_ = static_cast<float>(std::clamp(style[std::min(letter, style.size() - 1)] - 'a', 0, 25)) / ('m' - 'a');
		}
		const double seconds = now - last_.value_or(now);
		if (!last_ || takes <= 0.0f)
			lit_ = on ? 1.0f : 0.0f;
		else if (seconds > 0.0)
			lit_ = std::clamp(lit_ + static_cast<float>(seconds / takes) * (on ? 1.0f : -1.0f), 0.0f, 1.0f);
		last_ = now;
		return {lit_, bright_};
	}

	LightSwitches::LightSwitches(const level::Level& level)
	{
		for (const auto& light : level.lights)
		{
			auto group = std::ranges::find_if(groups_, [&](const Group& known) { return known.style == light.style && known.takes == light.seconds; });
			if (group == groups_.end())
				group = groups_.insert(groups_.end(), {light.style, light.seconds, {}});
			const auto at = static_cast<std::size_t>(group - groups_.begin());
			ofLight_.push_back(at);
			if (light.name != gmxmap::NoIndex)
				names_.try_emplace(level.String(light.name), at);
		}
		amounts_.resize(groups_.size(), {1.0f, 1.0f});
	}

	void LightSwitches::Update(double now, const std::function<std::string(unsigned style)>& styleOf)
	{
		for (std::size_t i = 0; i < groups_.size(); ++i)
			amounts_[i] = groups_[i].state.At(styleOf(groups_[i].style), groups_[i].takes, now);
	}

	std::optional<double> LightSwitches::Named(std::string_view name) const
	{
		const auto at = names_.find(name);
		if (at == names_.end())
			return std::nullopt;
		return amounts_[at->second].lit * amounts_[at->second].bright;
	}
}
