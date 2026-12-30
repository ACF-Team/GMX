#include "gmx/air/air_library.h"
#include "gmx/lua/gmx_table.h"
#include "gmx/lua/vector_library.h"

#include "lua/lua_harness.h"

#include <gtest/gtest.h>

#include <cmath>
#include <cstring>
#include <numbers>

// The entities' Lua in a LuaJIT state from the game's lua_shared.dll, with the little of the game it needs made up: what
// it registers, and that each realm's entities make that realm's Heavens

using gmx::tests::LuaHarness;
namespace air = gmx::air;
namespace lua = gmx::lua;
namespace world = gmx::world;

namespace
{
	/// EntityOf( handle, metatable ): laid out like GMod's
	int EntityOf(lua::lua_State* L)
	{
		const auto& api = *lua::LoadedApi();
		auto handle = static_cast<std::uint32_t>(api.tonumber(L, 1));
		auto userdata = static_cast<std::byte*>(api.newuserdata(L, lua::StockVectorSize));
		auto value = userdata + lua::InlineValueOffset;
		std::memcpy(userdata + lua::ValueOffset, &value, sizeof(value));
		userdata[lua::TypeOffset] = static_cast<std::byte>(lua::TypeEntity);
		std::memcpy(value, &handle, sizeof(handle));
		api.pushvalue(L, 2);
		api.setmetatable(L, -2);
		return 1;
	}

	constexpr const char* Game = R"lua(
isvector = function( v ) return type( v ) == "userdata" and getmetatable( v ).MetaName == "Vector" end
istable = function( v ) return type( v ) == "table" end
isstring = function( v ) return type( v ) == "string" end
isnumber = function( v ) return type( v ) == "number" end
isbool = function( v ) return type( v ) == "boolean" end
tobool = function( v ) return v ~= nil and v ~= false and v ~= 0 and v ~= "0" and v ~= "false" end
NULL = EntityOf( 0xFFFFFFFF, { __index = {} } )
IsValid = function( v ) return v ~= nil and v ~= NULL end
now = 5
CurTime = function() return now end
classes, hooks, globals = {}, {}, {}
scripted_ents = { Register = function( t, name ) classes[ name ] = t end }
hook = { Add = function( event, name, f ) hooks[ event ] = f end }
physenv = { GetAirDensity = function() return 2 end }
GetConVar = function() end
SetGlobal2Float = function( k, v ) globals[ k ] = v end
GetGlobal2Float = function( k, v ) return globals[ k ] or v end
engine = { TickInterval = function() return 1 / 66 end }
timer = { Simple = function() end }
all = {}
ents = { FindByClass = function( name ) local t = {} for _, e in ipairs( all ) do if e.ClassName == name then t[ #t + 1 ] = e end end return t end }
MOVETYPE_NONE, SOLID_NONE, TRANSMIT_ALWAYS = 0, 0, 0
local handles = 100
-- what the game's entities have themselves, which comes before a class's of the same name
own = {}
for name in string.gmatch( [[ GetAbsVelocity GetAngles GetClass GetCollisionBounds GetCollisionGroup GetColor GetCreationTime GetCreator GetCycle GetEffects
	GetElasticity GetFlags GetForward GetFriction GetGravity GetGroundEntity GetInternalVariable GetKeyValues GetMaterial GetModel GetModelScale GetMoveParent
	GetMoveType GetName GetNoDraw GetOwner GetParent GetPlaybackRate GetPos GetRenderMode GetRight GetSaveTable GetSequence GetSkin GetSolid GetSpawnFlags
	GetTable GetUp GetVar GetVelocity SetAngles SetColor SetCreator SetCycle SetElasticity SetFriction SetGravity SetMaterial SetModel SetModelScale SetMoveType
	SetName SetNoDraw SetOwner SetParent SetPlaybackRate SetPos SetSequence SetSkin SetSolid SetVar SetVelocity Activate Fire Health IsValid Remove Spawn ]], "%w+" ) do
	own[ name ] = function() return 0 end
end
-- as much of an entity as those use, its network variables in a table
function make( name )
	handles = handles + 1
	local games = {}
	local t = { ClassName = name, pos = Vector( 0, 0, 0 ), ang = Angle( 0, 0, 0 ), parent = NULL, vars = {} }
	for k, v in pairs( classes[ name ] ) do
		assert( not own[ k ], k )
		t[ k ] = v
	end
	local e = EntityOf( handles, { __index = function( _, k ) return games[ k ] or own[ k ] or t[ k ] end, __newindex = t } )
	t.NetworkVar = function( _, kind, slot, var )
		assert( slot >= 0 and slot < 32 and not t.vars[ kind .. slot ], kind .. slot )
		assert( not own[ "Get" .. var ] and not own[ "Set" .. var ], var )
		t.vars[ kind .. slot ] = var
		local value = kind == "Entity" and NULL or nil
		t[ "Set" .. var ] = function( _, v ) value = v end
		t[ "Get" .. var ] = function() return value end
	end
	games.GetPos = function() return t.pos end
	games.GetAngles = function() return t.ang end
	games.GetParent = function() return t.parent end
	t.IsMarkedForDeletion = function() return false end
	for _, f in ipairs{ "DrawShadow", "NextThink", "RestoreNetworkVars" } do t[ f ] = function() end end
	e:SetupDataTables()
	if ( SERVER ) then e:Initialize() end
	all[ #all + 1 ] = e
	return e
end
ents.Create = make
)lua";

	std::optional<LuaHarness> Start(air::Realm realm, std::string& error)
	{
		auto harness = LuaHarness::Create();
		if (!harness)
			return harness;
		const auto& api = harness->Api();
		auto* L = harness->State();
		if (auto vectors = lua::InstallVectorLibrary(api, L); !vectors)
			error = vectors.error();
		lua::InstallGmxTable(api, L);
		air::InstallAirLibrary(api, L, realm);
		api.pushcclosure(L, &EntityOf, 0);
		api.setfield(L, lua::GlobalsIndex, "EntityOf");
		error += harness->Run(realm == air::Realm::Server ? "SERVER, CLIENT = true, false" : "SERVER, CLIENT = false, true");
		error += harness->Run(gmx::tests::EntityOwn);
		error += harness->Run(Game);
		if (auto started = air::StartAirLua(api, L); !started)
			error += started.error();
		return harness;
	}
}

TEST(AirLibrary, RegistersEveryClassInBothRealms)
{
	for (auto realm : {air::Realm::Server, air::Realm::Client})
	{
		std::string error;
		auto harness = Start(realm, error);
		if (!harness)
			GTEST_SKIP() << "the game isn't installed";
		ASSERT_EQ(error, "");
		for (auto kind : world::HeavenKinds)
			EXPECT_EQ(harness->Run(("assert( classes[ '" + std::string(world::ClassOf(kind)) + "' ] )").c_str()), "");
		EXPECT_EQ(harness->Run("assert( gmx.GetAirDensityAtPos( Vector( 0, 0, 0 ) ) == 2 )"), "");
		EXPECT_NE(harness->Run("gmx.GetAirDensityAtPos( 5 )").find("Vector expected"), std::string::npos);
		EXPECT_EQ(harness->Run("assert( gmx.GetTimeOfDay() == nil and gmx.GetDayLength() == 0 )"), "");
		EXPECT_EQ(harness->Run("assert( ( gmx.SetTimeOfDay ~= nil ) == SERVER )"), "");
		// none of theirs is hidden by the entity's own
		for (auto kind : world::HeavenKinds)
			EXPECT_EQ(harness->Run(("make( '" + std::string(world::ClassOf(kind)) + "' )").c_str()), "");
	}
	air::ForgetHeavens(air::Realm::Server);
	air::ForgetHeavens(air::Realm::Client);
}

TEST(AirLibrary, TheClientTakesWhatIsNetworked)
{
	std::string error;
	auto harness = Start(air::Realm::Client, error);
	if (!harness)
		GTEST_SKIP() << "the game isn't installed";
	ASSERT_EQ(error, "");
	// every variable as the server would have sent it, the usual ones from the keys
	std::string setup = "a = make( 'gmx_atmosphere' )\n";
	auto name = [](const world::HeavenKey& key) { return std::string("Set") + std::string(key.method); };
	auto set = [&](const char* entity, world::HeavenKind kind) {
		for (const auto& key : world::KeysOf(kind))
		{
			auto number = [](double value) { return std::to_string(value); };
			std::string value = key.type == world::HeavenKeyType::Flag ? (key.usual.x != 0.0 ? "true" : "false") : number(key.usual.x);
			if (key.type == world::HeavenKeyType::Color || key.type == world::HeavenKeyType::Vector)
			{
				double scale = key.type == world::HeavenKeyType::Color ? 1.0 / 255.0 : 1.0;
				value = "Vector( " + number(key.usual.x * scale) + ", " + number(key.usual.y * scale) + ", " + number(key.usual.z * scale) + " )";
			}
			setup += std::string(entity) + ":" + name(key) + "( " + value + " )\n";
		}
	};
	set("a", world::HeavenKind::Atmosphere);
	setup += "l = make( 'gmx_atmosphere_layer' )\n";
	set("l", world::HeavenKind::Layer);
	setup += "c = make( 'gmx_day_cycle' )\n";
	set("c", world::HeavenKind::DayCycle);
	setup += "s = make( 'gmx_star' )\n";
	set("s", world::HeavenKind::Star);
	setup += R"lua(
a:SetPhysical( true ) a:SetKarmanLine( 100000 ) a:SetFallOff( 1000 )
l.parent = a l:SetLow( 2000 ) l:SetShare( 0.5 )
c:SetSince( 5 ) c:SetTimeOfDay( 6 ) c:SetStar( s )
s.ang = Angle( 90, 0, 0 )
for _, e in ipairs( all ) do e:Think() end
hooks.Think()
)lua";
	ASSERT_EQ(harness->Run(setup.c_str()), "");
	EXPECT_EQ(harness->Run("assert( math.abs( gmx.GetAirDensityAtPos( Vector( 0, 0, 2000 ) ) - 1 ) < 1e-6 )"), "");
	EXPECT_EQ(harness->Run("assert( gmx.GetTimeOfDay() == 6 ) now = 65 assert( math.abs( gmx.GetTimeOfDay() - 7 ) < 1e-6 )"), "");
	{
		const auto& heavens = air::HeavensNow(air::Realm::Client);
		ASSERT_EQ(heavens.atmospheres.size(), 1u);
		ASSERT_EQ(heavens.stars.size(), 1u);
		// overhead at noon, on the horizon at 6
		EXPECT_NEAR(heavens.stars[0].direction.z, 0.0, 1e-6);
	}
	// 100 units in a tenth of a second, twice
	ASSERT_EQ(harness->Run("for i = 1, 3 do now = now + 0.1 a.pos = a.pos + Vector( 100, 0, 0 ) for _, e in ipairs( all ) do e:Think() end end"), "");
	EXPECT_EQ(harness->Run("assert( math.abs( gmx.GetAirVelocityAtPos( a.pos ).x - 1000 ) < 1e-3 )"), "");
	EXPECT_NEAR(air::HeavensNow(air::Realm::Client).stars[0].direction.z, std::sin(15.0 * 3.14159265 / 180.0), 0.002);
	EXPECT_EQ(harness->Run("globals.gmx_airdensity = 0 hooks.Think() assert( gmx.GetAirDensityScale() == 0 )"), "");
	EXPECT_EQ(harness->Run("a:OnRemove() assert( gmx.GetAirDensityAtPos( Vector( 0, 0, 2000 ) ) == 0 )"), "");
	EXPECT_TRUE(air::HeavensNow(air::Realm::Client).atmospheres.empty());
	EXPECT_TRUE(air::HeavensNow(air::Realm::Server).atmospheres.empty());
	air::ForgetHeavens(air::Realm::Client);
}

TEST(AirLibrary, TheServersSunGoesByTheHour)
{
	std::string error;
	auto harness = Start(air::Realm::Server, error);
	if (!harness)
		GTEST_SKIP() << "the game isn't installed";
	ASSERT_EQ(error, "");
	auto height = [] { return world::StarHeightAt(air::HeavensNow(air::Realm::Server), {}).value_or(-999.0); };
	// overhead at noon, standing still
	ASSERT_EQ(harness->Run("s = make( 'gmx_star' ) s.ang = Angle( 90, 0, 0 ) s:Describe() gmx.SetTimeOfDay( 12 ) gmx.SetDayLength( 0 ) gmx.SetDayRunning( false )"), "");
	EXPECT_NEAR(height(), 90.0, 0.01);
	// 24 hours in 12 minutes from here on, long after the map started
	ASSERT_EQ(harness->Run("now = 400 for _, e in ipairs( all ) do if e.Think then e:Think() end end gmx.SetTimeOfDay( 17 ) gmx.SetDayLength( 12 ) gmx.SetDayRunning( true )"), "");
	EXPECT_EQ(harness->Run("assert( math.abs( gmx.GetTimeOfDay() - 17 ) < 1e-6, gmx.GetTimeOfDay() )"), "");
	EXPECT_NEAR(height(), 15.0, 0.01);
	ASSERT_EQ(harness->Run("now = 415 for _, e in ipairs( all ) do if e.Think then e:Think() end end"), "");
	EXPECT_EQ(harness->Run("assert( math.abs( gmx.GetTimeOfDay() - 17.5 ) < 1e-6, gmx.GetTimeOfDay() )"), "");
	EXPECT_NEAR(height(), 7.5, 0.01);
	air::ForgetHeavens(air::Realm::Server);
}
