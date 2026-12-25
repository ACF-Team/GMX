#pragma once

#include "gmx/lua/lua_api.h"
#include "gmx/math/vector.h"

#include <expected>
#include <optional>
#include <string>
#include <string_view>

// util.TableToJSON writes a Vector as the string "[x y z]" from its floats, and util.JSONToTable reads one back into
// floats. Saves and dupes are kept that way. Far ones are written and read in double here

namespace gmx::server
{
	/// "[x y z]", with as many digits as the doubles need
	std::string JsonVector(const math::Vector3d& value);
	/// The text with its far vectors' strings marked, for the game to leave them strings. Nothing if it has none
	std::optional<std::string> MarkJsonVectors(std::string_view json);
	/// A marked string's vector
	std::optional<math::Vector3d> MarkedJsonVector(std::string_view text);

	std::expected<void, std::string> InstallJsonFunctions(const lua::Api& api, lua::lua_State* L);
}
