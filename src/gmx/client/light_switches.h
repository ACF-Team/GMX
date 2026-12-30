#pragma once

#include "gmx/level/level.h"

#include "shaderapi/gmx_shaderapi.h"

#include <cstddef>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// What's on of a map's lights. Source's way: each name has a light style, a text of letters that the engine sends to everyone, and
// the outputs of the light entity of that name change it. 'a' is off, 'm' as bright as it says and 'z' twice that, ten letters a
// second

namespace gmx::client
{
	/// Lights that come on and go off together
	class LightSwitch
	{
	public:
		/// How many of them are lit and how bright. style: its letters. takes: how long all of them take to come on. now: seconds
		GmxLampAmount At(std::string_view style, float takes, double now);

	private:
		std::optional<double> last_;
		float lit_ = 0.0f;
		float bright_ = 1.0f;
	};

	class LightSwitches
	{
	public:
		explicit LightSwitches(const level::Level& level);

		/// By LIGHTS record, its switch
		std::size_t Of(std::uint32_t light) const { return ofLight_[light]; }
		std::size_t Count() const { return groups_.size(); }

		/// Once a frame. styleOf: a light style's letters
		void Update(double now, const std::function<std::string(unsigned style)>& styleOf);
		std::span<const GmxLampAmount> Amounts() const { return amounts_; }
		/// How bright the lights of that name are, 1 for on. Nullopt for a name none has
		std::optional<double> Named(std::string_view name) const;

	private:
		struct Group
		{
			unsigned style;
			float takes;
			LightSwitch state;
		};
		std::vector<Group> groups_;
		std::vector<std::size_t> ofLight_;
		std::vector<GmxLampAmount> amounts_;
		std::map<std::string, std::size_t, std::less<>> names_;
	};
}
