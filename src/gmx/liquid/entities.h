#pragma once

#include "gmx/lua/lua_api.h"

#include <expected>
#include <string>

// A lake or river tied to a func_water_analog stands where that is, on the server and on its clients: Level::liquidMoves.
// The entity is Source's own. GMX's Lua only looks at it, and gives it the input SetFlow

namespace gmx::liquid
{
	/// After includes/init.lua
	std::expected<void, std::string> StartEntities(const lua::Api& api, lua::lua_State* L, bool server);
}
