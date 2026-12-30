#include "gmx/level/level.h"
#include "gmx/liquid/entities.h"

#include "lua/lua_harness.h"

#include <gtest/gtest.h>

#include <memory>

// The Lua that follows the game's func_water_analog, in a LuaJIT state from its lua_shared.dll with the little of the game it
// needs made up

using gmx::tests::LuaHarness;
namespace level = gmx::level;
namespace liquid = gmx::liquid;

namespace
{
	constexpr const char* Game = R"lua(
hooks, timers = {}, {}
hook = {
	Add = function( event, name, f ) hooks[ event ] = f end,
	Remove = function( event ) hooks[ event ] = nil end
}
timer = { Simple = function( _, f ) timers[ #timers + 1 ] = f end }
function tick()
	local now = timers
	timers = {}
	for _, f in ipairs( now ) do f() end
	if ( hooks.Tick ) then hooks.Tick() end
	if ( hooks.Think ) then hooks.Think() end
end
IsValid = function( e ) return e ~= nil and e.valid end
function make( class, model, z )
	local e = { valid = true, z = z, vars = {}, color = { r = 255, g = 255, b = 255 }, material = "" }
	e.GetClass = function() return class end
	e.GetModel = function() return model end
	e.GetPos = function() return { z = e.z } end
	e.GetColor = function() return e.color end
	e.GetMaterial = function() return e.material end
	e.SetNW2Float = function( _, k, v ) e.vars[ k ] = v end
	e.GetNW2Float = function( _, k, v ) return e.vars[ k ] or v end
	return e
end
function remove( e, fullUpdate )
	hooks.EntityRemoved( e, fullUpdate )
	e.valid = false
end
)lua";

	/// A lake that model 3 moves, drawn at 40 and 100 deep, and a river that model 4 does
	std::shared_ptr<level::Level> Liquids()
	{
		auto made = std::make_shared<level::Level>();
		made->liquidBodies = {{0, -1, 0x20, 0, 500.0, 200.0, 100.0, 0.0, 0.0, 1.0, 3}, {0, -1, 0x20, 0, 0.0, 0.0, 60.0, 0.0, 150.0, 1.0, 4}};
		made->liquidMoves = std::make_unique<liquid::Moves>(made->liquidBodies);
		made->liquidMoves->DrawnAt(3, 40.0);
		level::SetCurrentLevel(made);
		return made;
	}

	std::optional<LuaHarness> Start(bool server, std::string& error)
	{
		auto harness = LuaHarness::Create();
		if (!harness)
			return harness;
		error = harness->Run(server ? "SERVER, CLIENT = true, false" : "SERVER, CLIENT = false, true");
		error += harness->Run(Game);
		if (auto started = liquid::StartEntities(harness->Api(), harness->State(), server); !started)
			error += started.error();
		return harness;
	}
}

TEST(LiquidEntities, TheServerSaysWhereTheyAre)
{
	std::string error;
	auto harness = Start(true, error);
	if (!harness)
		GTEST_SKIP() << "the game isn't installed";
	ASSERT_EQ(error, "");
	const auto map = Liquids();
	const auto& moves = *map->liquidMoves;
	const auto run = [&](const char* code) { return harness->Run(code); };
	// a door and water of another map's kind are nothing to it, and nothing runs for them
	EXPECT_EQ(run("hooks.OnEntityCreated( make( 'func_door', '*3', 0 ) ) hooks.OnEntityCreated( make( 'func_water_analog', '*9', 0 ) ) tick() assert( not hooks.Tick )"), "");
	EXPECT_FALSE(moves.Served());

	EXPECT_EQ(run("lake = make( 'func_water_analog', '*3', 40 ) river = make( 'func_water_analog', '*4', 0 ) hooks.OnEntityCreated( lake ) hooks.OnEntityCreated( river ) tick()"), "");
	EXPECT_TRUE(moves.Served());
	EXPECT_EQ(moves.Rise(0), 0.0);
	EXPECT_EQ(moves.Flow(1), 1.0);
	EXPECT_EQ(run("for i = 1, 20 do tick() end hooks.AcceptInput( lake, 'Close' ) lake.z = -10 tick()"), "");
	EXPECT_EQ(moves.Rise(0), -50.0);
	EXPECT_EQ(run("lake.z = -60 tick()"), "");
	EXPECT_TRUE(moves.Empty(0));
	// one that something else moves is noticed too
	EXPECT_EQ(run("for i = 1, 20 do tick() end lake.z = 0 for i = 1, 4 do tick() end"), "");
	EXPECT_EQ(moves.Rise(0), -40.0);

	EXPECT_EQ(run("assert( hooks.AcceptInput( river, 'SetFlow', nil, nil, '-75' ) == true ) assert( hooks.AcceptInput( river, 'Open' ) == nil ) tick()"), "");
	EXPECT_EQ(moves.Flow(1), -0.5);
	EXPECT_EQ(run("hooks.AcceptInput( river, 'setflow', nil, nil, 'fast' ) tick()"), "");
	EXPECT_EQ(moves.Flow(1), -0.5);

	EXPECT_EQ(moves.LookOf(0), nullptr);
	EXPECT_EQ(run("lake.color = { r = 80, g = 60, b = 40 } lake.material = 'nature/lava' for i = 1, 4 do tick() end"), "");
	ASSERT_NE(moves.LookOf(0), nullptr);
	EXPECT_EQ(moves.LookOf(0)->material, "nature/lava");
	EXPECT_EQ((*moves.LookOf(0)->color)[0], 80.0f);
	EXPECT_EQ(moves.LookOf(1), nullptr);

	// the map cleaned up: the next one is there before the old one goes
	EXPECT_EQ(run("old = lake lake = make( 'func_water_analog', '*3', 40 ) hooks.OnEntityCreated( lake ) tick() remove( old ) tick()"), "");
	EXPECT_FALSE(moves.Empty(0));
	EXPECT_EQ(moves.Rise(0), 0.0);
	EXPECT_EQ(moves.LookOf(0), nullptr);
	EXPECT_EQ(run("remove( lake )"), "");
	EXPECT_TRUE(moves.Empty(0));
	EXPECT_EQ(run("remove( river ) assert( not hooks.Tick )"), "");
	level::SetCurrentLevel(nullptr);
}

TEST(LiquidEntities, AClientGoesByItsOwnUnlessTheServersHere)
{
	std::string error;
	auto harness = Start(false, error);
	if (!harness)
		GTEST_SKIP() << "the game isn't installed";
	ASSERT_EQ(error, "");
	const auto map = Liquids();
	auto& moves = *map->liquidMoves;
	const auto run = [&](const char* code) { return harness->Run(code); };
	EXPECT_EQ(run("hooks.NetworkEntityCreated( make( 'prop_physics', 'models/a.mdl', 0 ) ) assert( not hooks.Think )"), "");
	EXPECT_EQ(run("lake = make( 'class C_BaseEntity', '*3', -10 ) hooks.NetworkEntityCreated( lake )"), "");
	EXPECT_EQ(moves.Rise(0), -50.0);
	// a full update takes it away and brings it back
	EXPECT_EQ(run("remove( lake, true ) tick()"), "");
	EXPECT_FALSE(moves.Empty(0));
	EXPECT_EQ(run("lake = make( 'class C_BaseEntity', '*3', -20 ) hooks.NetworkEntityCreated( lake ) tick()"), "");
	EXPECT_EQ(moves.Rise(0), -60.0);

	moves.Serve();
	EXPECT_EQ(run("lake.z = 40 tick() remove( lake )"), "");
	EXPECT_EQ(moves.Rise(0), -60.0);
	EXPECT_FALSE(moves.Empty(0));
	level::SetCurrentLevel(nullptr);
}
