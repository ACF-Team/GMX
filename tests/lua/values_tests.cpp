#include "gmx/lua/gmx_table.h"
#include "gmx/lua/values.h"

#include "lua/lua_harness.h"

#include <gtest/gtest.h>

// The named values' Lua in a LuaJIT state from the game's lua_shared.dll, with the little of the game it needs made up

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
isstring = function( v ) return type( v ) == "string" end
isnumber = function( v ) return type( v ) == "number" end
isvector = function( v ) return type( v ) == "table" and v.z ~= nil end
tobool = function( v ) return v ~= nil and v ~= false and v ~= 0 and v ~= "0" and v ~= "false" end
IsValid = function( v ) return v ~= nil and not v.gone end
now = 10
CurTime = function() return now end
math.Clamp = function( v, low, high ) return math.max( low, math.min( high, v ) ) end
classes, all, fired, proxies = {}, {}, {}, {}
scripted_ents = { Register = function( t, name ) classes[ name ] = t end }
hooks = {}
hook = { Add = function( event, _, f ) hooks[ event ] = f end }
matproxy = { Add = function( t ) proxies[ t.name ] = t end }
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
near = function( a, b ) if math.abs( a - b ) > 1e-6 then error( a .. " isn't " .. b, 2 ) end end
)lua";

	std::optional<LuaHarness> Start(bool server, std::string& error)
	{
		auto harness = LuaHarness::Create();
		if (!harness)
			return harness;
		lua::InstallGmxTable(harness->Api(), harness->State());
		error = harness->Run(server ? "SERVER, CLIENT = true, false" : "SERVER, CLIENT = false, true");
		error += harness->Run(gmx::tests::EntityOwn);
		error += harness->Run(Game);
		if (auto started = lua::StartValues(harness->Api(), harness->State(), &SunHeight); !started)
			error += started.error();
		return harness;
	}
}

TEST(NamedValues, AChangeTakesItsTimeAndGoesOnFromWhereItIs)
{
	std::string error;
	auto harness = Start(true, error);
	if (!harness)
		GTEST_SKIP() << "the game isn't installed";
	ASSERT_EQ(error, "");
	EXPECT_EQ(harness->Run(R"lua(
assert( gmx.GetValue( "lights" ) == nil )
v = make( "gmx_value" )
v:KeyValue( "TargetName", "lights" ) v:KeyValue( "on", "0.6" ) v:KeyValue( "seconds", "100" )
near( gmx.GetValue( "lights" ), 0 )
assert( v:AcceptInput( "TurnOn" ) )
now = 60 near( gmx.GetValue( "lights" ), 0.3 )
-- back before it's there, in as many seconds
v:AcceptInput( "Toggle" )
near( gmx.GetValue( "lights" ), 0.3 )
now = 110 near( gmx.GetValue( "lights" ), 0.15 )
now = 1000 near( gmx.GetValue( "lights" ), 0 )
v:AcceptInput( "Toggle" ) now = 2000 near( gmx.GetValue( "lights" ), 0.6 )
v:AcceptInput( "SetSeconds", nil, nil, "0" ) v:AcceptInput( "SetValue", nil, nil, "-3.5" )
near( gmx.GetValue( "lights" ), -3.5 )
assert( not v:AcceptInput( "Explode" ) and not v:AcceptInput( "SetValue", nil, nil, "much" ) )
)lua"),
		"");
}

TEST(NamedValues, LuaSetsThemAndTheLastOneCounts)
{
	std::string error;
	auto harness = Start(true, error);
	if (!harness)
		GTEST_SKIP() << "the game isn't installed";
	ASSERT_EQ(error, "");
	EXPECT_EQ(harness->Run(R"lua(
gmx.SetValue( "tide", 5 )
near( gmx.GetValue( "tide" ), 5 )
now = 20 gmx.SetValue( "tide", 15, 10 )
now = 25 near( gmx.GetValue( "tide" ), 10 )
other = make( "gmx_value" ) other:SetValueName( "tide" )
now = 30 near( gmx.GetValue( "tide" ), 15 )
now = 31 other:SetValue( 2, 0 )
near( gmx.GetValue( "tide" ), 2 )
other.gone = true
near( gmx.GetValue( "tide" ), 15 )
)lua"),
		"");
	EXPECT_NE(harness->Run("gmx.SetValue( 5, 5 )").find("string expected"), std::string::npos);
	EXPECT_NE(harness->Run("gmx.SetValue( 'a', 'b' )").find("number expected"), std::string::npos);
}

TEST(NamedValues, TheProxyWritesWhatTheMaterialAsksFor)
{
	std::string error;
	auto harness = Start(false, error);
	if (!harness)
		GTEST_SKIP() << "the game isn't installed";
	ASSERT_EQ(error, "");
	EXPECT_EQ(harness->Run(R"lua(
assert( gmx.SetValue == nil and not classes.gmx_light_sensor )
set = {}
material = { GetString = function( _, var ) return ( { [ "$color2" ] = "[1 1 1]", [ "$amount" ] = "1" } )[ var ] end }
for _, kind in ipairs{ "Int", "Float", "Vector" } do material[ "Set" .. kind ] = function( _, var, value ) set[ var ] = value end end
bind = function( keys ) local p = setmetatable( {}, { __index = proxies.GMXValue } ) p:init( material, keys ) p:bind( material ) end
-- without a value of that name it's as it would be without a proxy
bind{ name = "lights", resultVar = "$amount" } near( set[ "$amount" ], 1 )
v = make( "gmx_value" ) v:SetValueName( "lights" ) v:SetFrom( 0 ) v:SetTo( 1 ) v:SetSince( 0 ) v:SetSeconds( 40 )
bind{ name = "lights", resultvar = "$amount" } near( set[ "$amount" ], 0.25 )
bind{ name = "lights", resultvar = "$amount", scale = "2", offset = "1" } near( set[ "$amount" ], 1.5 )
bind{ name = "lights", resultvar = "$color2" } near( set[ "$color2" ].y, 0.25 )
bind{ name = "lights", resultvar = "$frame", scale = "4" } assert( set[ "$frame" ] == 1 )
hooks.PreRender()
)lua"),
		"");
	EXPECT_NEAR(lua::ShownValue("lights").value_or(-1.0), 0.25, 1e-6);
	EXPECT_FALSE(lua::ShownValue("other"));
	EXPECT_EQ(harness->Run("v.gone = true hooks.PreRender()"), "");
	EXPECT_FALSE(lua::ShownValue("lights"));
}

TEST(NamedValues, TheSensorTellsNightFromDay)
{
	std::string error;
	auto harness = Start(true, error);
	if (!harness)
		GTEST_SKIP() << "the game isn't installed";
	ASSERT_EQ(error, "");
	auto at = [&](double height) {
		sun = height;
		EXPECT_EQ(harness->Run("fired = {} s:Think()"), "");
	};
	ASSERT_EQ(harness->Run("s = make( 'gmx_light_sensor' ) s:KeyValue( 'OnDark', 'lights,TurnOn,,0,-1' ) assert( s.stored == 'OnDark=lights,TurnOn,,0,-1' )"), "");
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
