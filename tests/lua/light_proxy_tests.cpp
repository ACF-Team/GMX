#include "gmx/lua/gmx_table.h"
#include "gmx/lua/light_proxy.h"

#include "lua/lua_harness.h"

#include <gtest/gtest.h>

#include <string_view>

// The proxy's Lua in a LuaJIT state from the game's lua_shared.dll, with a material made up

using gmx::tests::LuaHarness;
namespace lua = gmx::lua;

namespace
{
	int LightNamed(lua::lua_State* L)
	{
		const auto& api = *lua::LoadedApi();
		const char* name = api.tolstring(L, 1, nullptr);
		if (name && std::string_view(name) == "city")
			api.pushnumber(L, 0.25);
		else
			api.pushnil(L);
		return 1;
	}

	constexpr const char* Game = R"lua(
proxies, set = {}, {}
matproxy = { Add = function( t ) proxies[ t.name ] = t end }
Vector = function( x, y, z ) return { x = x, y = y, z = z } end
near = function( a, b ) if math.abs( a - b ) > 1e-6 then error( a .. " isn't " .. b, 2 ) end end
material = { GetString = function( _, var ) return ( { [ "$color2" ] = "[1 1 1]", [ "$amount" ] = "1" } )[ var ] end }
for _, kind in ipairs{ "Int", "Float", "Vector" } do material[ "Set" .. kind ] = function( _, var, value ) set[ var ] = value end end
bind = function( keys ) local p = setmetatable( {}, { __index = proxies.GMXLight } ) p:init( material, keys ) p:bind( material ) end
)lua";
}

TEST(LightProxy, PutsALightsStateInAMaterial)
{
	auto harness = LuaHarness::Create();
	if (!harness)
		GTEST_SKIP() << "the game isn't installed";
	ASSERT_EQ(harness->Run(Game), "");
	const auto started = lua::StartLightProxy(harness->Api(), harness->State(), &LightNamed);
	ASSERT_TRUE(started) << started.error();
	EXPECT_EQ(harness->Run(R"lua(
bind{ name = "city", resultVar = "$amount" } near( set[ "$amount" ], 0.25 )
bind{ name = "city", resultvar = "$amount", scale = "2", offset = "1" } near( set[ "$amount" ], 1.5 )
bind{ name = "city", resultvar = "$color2" } near( set[ "$color2" ].y, 0.25 )
bind{ name = "city", resultvar = "$frame", scale = "4" } assert( set[ "$frame" ] == 1 )
-- as without the proxy where the map has no such light
bind{ name = "nobody", resultvar = "$amount" } near( set[ "$amount" ], 1 )
)lua"),
		"");
}
