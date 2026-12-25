#include "gmx/lua/editor_play.h"
#include "gmx/lua/vector_library.h"

#include "lua/lua_harness.h"

#include <gtest/gtest.h>

using gmx::tests::LuaHarness;
namespace lua = gmx::lua;

namespace
{
	constexpr const char* Game = R"lua(
hooks, later, deleted = {}, {}, 0
hook = { Add = function( event, name, f ) hooks[ event ] = f end, Remove = function( event ) hooks[ event ] = nil end }
file = { Read = function() return text end, Delete = function() deleted = deleted + 1 end }
game = { IsDedicated = function() return dedicated end, GetMap = function() return "town" end, SinglePlayer = function() return false end }
timer = { Simple = function( _, f ) later[ #later + 1 ] = f end }
util = { TraceHull = function() return trace end }
IsValid = function( v ) return v ~= nil end
vector_origin = Vector( 0, 0, 0 )
MOVETYPE_NOCLIP = 8
function player( host )
	local p = { IsListenServerHost = function() return host end, GetViewOffset = function() return Vector( 0, 0, 64 ) end, GetHull = function() return Vector(), Vector() end }
	for _, name in ipairs{ "SetPos", "SetMoveType", "SetEyeAngles", "SetLocalVelocity" } do p[ name ] = function( self, value ) self[ name .. "To" ] = value end end
	return p
end
function spawn( p ) if hooks.PlayerSpawn then hooks.PlayerSpawn( p ) end for _, f in ipairs( later ) do f() end later = {} end
)lua";

	std::string Start(LuaHarness& harness, const char* before)
	{
		std::string error;
		if (auto vectors = lua::InstallVectorLibrary(harness.Api(), harness.State()); !vectors)
			error = vectors.error();
		error += harness.Run(Game);
		error += harness.Run(before);
		if (auto started = lua::StartEditorPlay(harness.Api(), harness.State()); !started)
			error += started.error();
		return error;
	}
}

TEST(EditorPlay, TheHostSpawnsWhereTheCameraWasOnce)
{
	auto harness = LuaHarness::Create();
	if (!harness)
		GTEST_SKIP() << "the game isn't installed";
	ASSERT_EQ(Start(*harness, "text = 'town 1.5 -2 300 10 -90' trace = { Hit = false }"), "");
	EXPECT_EQ(harness->Run("assert( deleted == 1 ) local other = player( false ) spawn( other ) assert( not other.SetPosTo )"), "");
	EXPECT_EQ(harness->Run("local p = player( true ) spawn( p ) assert( p.SetPosTo == Vector( 1.5, -2, 236 ) and p.SetMoveTypeTo == 8 )"), "");
	EXPECT_EQ(harness->Run("local p = player( true ) spawn( p ) assert( not p.SetPosTo )"), "");
}

TEST(EditorPlay, StandsOnTheFloorUnderIt)
{
	auto harness = LuaHarness::Create();
	if (!harness)
		GTEST_SKIP() << "the game isn't installed";
	ASSERT_EQ(Start(*harness, "text = 'town 0 0 100 0 0' trace = { Hit = true, HitPos = Vector( 0, 0, 5 ) }"), "");
	EXPECT_EQ(harness->Run("local p = player( true ) spawn( p ) assert( p.SetPosTo == Vector( 0, 0, 5 ) and not p.SetMoveTypeTo )"), "");
}

TEST(EditorPlay, OtherMapsAndServersAreLeftAlone)
{
	for (const char* before : {"text = 'city 0 0 100 0 0'", "text = 'town 1 2'", "text = nil", "text = 'town 0 0 100 0 0' dedicated = true"})
	{
		auto harness = LuaHarness::Create();
		if (!harness)
			GTEST_SKIP() << "the game isn't installed";
		ASSERT_EQ(Start(*harness, before), "") << before;
		EXPECT_EQ(harness->Run("assert( not hooks.PlayerSpawn and deleted == 0 )"), "") << before;
	}
}
