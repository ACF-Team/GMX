#pragma once

#include "gmx/lua/lua_api.h"

#include <expected>
#include <string>

// gmx_light_sensor: tells night from day where it stands, for a map's outputs

namespace gmx::lua
{
	/// Server only, once the air's Lua (air/entities_lua.h) is there. sunHeight: how many degrees over the horizon the highest sun is
	/// at a Vector, nil without any
	std::expected<void, std::string> StartLightSensor(const Api& api, lua_State* L, CFunction sunHeight);
}
