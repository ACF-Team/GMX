#pragma once

#include "gmx/lua/lua_api.h"

#include <expected>
#include <string>

// The material proxy GMXLight, which puts how bright the map's lights of a name are into one of a material's values:
//	Proxies { GMXLight { name "city_windows" resultVar "$gmx_glowamount" scale 1 offset 0 } }

namespace gmx::lua
{
	/// Client only. lightNamed: how bright the lights of a name are, 1 for on, nil without any of that name
	std::expected<void, std::string> StartLightProxy(const Api& api, lua_State* L, CFunction lightNamed);
}
