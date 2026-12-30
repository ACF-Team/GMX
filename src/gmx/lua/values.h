#pragma once

#include "gmx/lua/lua_api.h"

#include <expected>
#include <optional>
#include <string>
#include <string_view>

// Named values and what goes by them: gmx_value, a number that slides from one to another, gmx_light_sensor, which tells night from
// day, the GMXValue material proxy, gmx.GetValue and gmx.SetValue. A change is sent once, as where it goes from and to, when and how
// long it takes, and everyone works out the rest

namespace gmx::lua
{
	/// Both realms, once the air's Lua (air/entities_lua.h) is there. sunHeight: how many degrees over the horizon the highest sun is
	/// at a Vector, nil without any
	std::expected<void, std::string> StartValues(const Api& api, lua_State* L, CFunction sunHeight);

	/// What one is in the frame that's being drawn, on the client. Nullopt without one of that name. Main thread
	std::optional<double> ShownValue(std::string_view name);
}
