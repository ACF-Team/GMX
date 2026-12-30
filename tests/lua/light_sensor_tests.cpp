#include "gmx/lua/gmx_table.h"
#include "gmx/lua/light_sensor.h"

#include "lua/lua_harness.h"

#include <gtest/gtest.h>

// The sensor's Lua in a LuaJIT state from the game's lua_shared.dll, with the little of the game it needs made up

using gmx::tests::LuaHarness;
namespace lua = gmx::lua;

namespace
{
	double sun = 45.0;
	bool noSun = false;

	int SunHeight(lua::lua_State* L)
	{
		const auto& api = *lua::LoadedApi();
		if (noSun)
			api.pushnil(L);
		else
			api.pushnumber(L, sun);
		return 1;
	}

	constexpr const char* Game = R"lua(
isvector = function( v ) return type( v ) == "table" and v.z ~= nil end
tobool = function( v ) return v ~= nil and v ~= false and v ~= 0 and v ~= "0" and v ~= "false" end
IsValid = function( v ) return v ~= nil and not v.gone end
now = 10
CurTime = function() return now end
math.Clamp = function( v, low, high ) return math.max( low, math.min( high, v ) ) end
classes, all, fired = {}, {}, {}
scripted_ents = { Register = function( t, name ) classes[ name ] = t end }
gmx.GetDayCycle = function() return dayCycle end
Vector = function( x, y, z ) return { x = x, y = y, z = z } end
make = function( name )
	for k in pairs( classes[ name ] or {} ) do assert( not own[ k ], k ) end
	local e = setmetatable( { ClassName = name }, { __index = classes[ name ] } )
	e.NetworkVar = function( self, kind, _, var )
		local value = kind == "String" and "" or 0
		assert( not own[ "Set" .. var ] and not own[ "Get" .. var ], var )
		self[ "Set" .. var ] = function( _, v ) value = v end
		self[ "Get" .. var ] = function() return value end
	end
	for _, f in ipairs{ "SetSolid", "SetMoveType", "DrawShadow", "NextThink", "SetName", "Spawn" } do e[ f ] = function() end end
	e.GetPos = function() return Vector( 0, 0, 0 ) end
	e.TriggerOutput = function( _, name ) fired[ #fired + 1 ] = name end
	e.StoreOutput = function( self, name, value ) self.stored = name .. "=" .. value end
	if ( e.SetupDataTables ) then e:SetupDataTables() end
	if ( SERVER and e.Initialize ) then e:Initialize() end
	all[ #all + 1 ] = e
	return e
end
ents = { Create = make, FindByClass = function( name ) local t = {} for _, e in ipairs( all ) do if e.ClassName == name then t[ #t + 1 ] = e end end return t end }
)lua";

	std::optional<LuaHarness> Start(std::string& error)
	{
		auto harness = LuaHarness::Create();
		if (!harness)
			return harness;
		lua::InstallGmxTable(harness->Api(), harness->State());
		error = harness->Run("SERVER, CLIENT = true, false");
		error += harness->Run(gmx::tests::EntityOwn);
		error += harness->Run(Game);
		if (auto started = lua::StartLightSensor(harness->Api(), harness->State(), &SunHeight); !started)
			error += started.error();
		return harness;
	}
}

TEST(LightSensor, TellsNightFromDay)
{
	std::string error;
	auto harness = Start(error);
	if (!harness)
		GTEST_SKIP() << "the game isn't installed";
	ASSERT_EQ(error, "");
	auto at = [&](double height) {
		sun = height;
		EXPECT_EQ(harness->Run("fired = {} s:Think()"), "");
	};
	ASSERT_EQ(harness->Run("s = make( 'gmx_light_sensor' ) s:KeyValue( 'OnDark', 'city_lights,TurnOn,,0,-1' ) assert( s.stored == 'OnDark=city_lights,TurnOn,,0,-1' )"), "");
	// at the start the one that's true, once
	at(40.0);
	EXPECT_EQ(harness->Run("assert( #fired == 1 and fired[ 1 ] == 'OnLight' )"), "");
	at(1.0);
	EXPECT_EQ(harness->Run("assert( #fired == 0 )"), "");
	at(-2.5);
	EXPECT_EQ(harness->Run("assert( #fired == 1 and fired[ 1 ] == 'OnDark' )"), "");
	// not back and forth in between
	at(1.9);
	EXPECT_EQ(harness->Run("assert( #fired == 0 )"), "");
	EXPECT_EQ(harness->Run("s:AcceptInput( 'Test' ) assert( fired[ 1 ] == 'OnDark' )"), "");
	EXPECT_EQ(harness->Run("s:AcceptInput( 'Disable' )"), "");
	at(30.0);
	EXPECT_EQ(harness->Run("assert( #fired == 0 ) s:AcceptInput( 'Enable' )"), "");
	at(30.0);
	EXPECT_EQ(harness->Run("assert( fired[ 1 ] == 'OnLight' )"), "");
	// env_sun's where that's all there is, the Sun Editor turns it
	EXPECT_EQ(harness->Run(R"lua(
way = { x = 0, y = 1, z = -1, LengthSqr = function() return 2 end, GetNormalized = function() return { z = -0.7 } end }
e = make( "env_sun" ) e.GetInternalVariable = function() return way end
fired = {} s:Think() assert( fired[ 1 ] == "OnDark" )
)lua"),
		"");
	noSun = true;
	EXPECT_EQ(harness->Run("e.ClassName = '' fired = {} s:Think() assert( #fired == 0 )"), "");
	noSun = false;
}
