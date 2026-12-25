#pragma once

#include "gmx/lua/lua_api.h"

#include <expected>
#include <string>

// The editor's Play leaves where its camera was in garrysmod/data/gmx_play.txt: the map, x y z, pitch and yaw. The one
// who hosts that map spawns there once

namespace gmx::lua
{
	/// Server only, after includes/init.lua
	std::expected<void, std::string> StartEditorPlay(const Api& api, lua_State* L);
}
