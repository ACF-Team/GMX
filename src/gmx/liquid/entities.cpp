#include "gmx/liquid/entities.h"

#include "gmx/level/level.h"

#include <array>
#include <string_view>
#include <utility>

namespace gmx::liquid
{
	namespace
	{
		using lua::lua_State;

		constexpr std::string_view Source = R"lua(
local native = ...
local SERVER = SERVER
local IsValid, tonumber, match, pairs = IsValid, tonumber, string.match, pairs
local Flow = "gmx_liquidflow"

-- by the brush model the entity has, and that by the entity
local tied, models = {}, {}

local function tell( model, its )
	local ent = its.ent
	-- a client's is away for a moment in a full update
	if ( !IsValid( ent ) ) then return end
	local z, color = ent:GetPos().z, ent:GetColor()
	native.Move( model, z, ent:GetNW2Float( Flow, its.flow ), color.r, color.g, color.b, ent:GetMaterial() )
	its.still = z == its.z && its.still + 1 || 0
	its.z = z
end

local turn = 0
local function follow()
	turn = turn + 1
	for model, its in pairs( tied ) do
		-- one that stands still is only looked at now and then
		if ( its.still < 4 || ( turn + model ) % 4 == 0 ) then tell( model, its ) end
	end
end

local function tie( ent )
	local model = tonumber( match( ent:GetModel() || "", "^%*(%d+)$" ) )
	local flow = model && native.FlowOf( model )
	if ( !flow ) then return end
	if ( !next( tied ) ) then hook.Add( SERVER && "Tick" || "Think", "gmx.liquids", follow ) end
	tied[ model ] = { ent = ent, flow = flow, still = 0 }
	models[ ent ] = model
	tell( model, tied[ model ] )
end

hook.Add( "EntityRemoved", "gmx.liquids", function( ent, fullUpdate )
	local model = models[ ent ]
	if ( !model ) then return end
	models[ ent ] = nil
	-- a map that's cleaned up has the next one already
	if ( fullUpdate || tied[ model ].ent != ent ) then return end
	tied[ model ] = nil
	native.Remove( model )
	if ( !next( tied ) ) then hook.Remove( SERVER && "Tick" || "Think", "gmx.liquids" ) end
end )

if ( !SERVER ) then
	hook.Add( "NetworkEntityCreated", "gmx.liquids", tie )
	return
end

hook.Add( "OnEntityCreated", "gmx.liquids", function( ent )
	if ( ent:GetClass() != "func_water_analog" ) then return end
	-- its model comes with its keys
	timer.Simple( 0, function()
		if ( IsValid( ent ) ) then tie( ent ) end
	end )
end )

hook.Add( "AcceptInput", "gmx.liquids", function( ent, input, activator, caller, value )
	local model = models[ ent ]
	if ( !model ) then return end
	tied[ model ].still = 0
	if ( string.lower( input ) != "setflow" ) then return end
	value = tonumber( value )
	if ( value ) then ent:SetNW2Float( Flow, value ) end
	return true
end )
)lua";

		const lua::Api& Lua()
		{
			return *lua::LoadedApi();
		}

		/// The level's, for the model at 1. Null for one that moves no liquid
		Moves* MovesAt(lua_State* L, std::uint32_t& model)
		{
			const auto level = level::CurrentLevel();
			const double number = Lua().tonumber(L, 1);
			double low = 0.0, high = 0.0;
			model = number >= 1.0 && number < 4294967296.0 ? static_cast<std::uint32_t>(number) : 0;
			return level && level->liquidMoves && level->liquidMoves->RangeOf(model, low, high) ? level->liquidMoves.get() : nullptr;
		}

		/// How fast it flows as it's drawn, nothing for a model that isn't a liquid's
		int FlowOf(lua_State* L)
		{
			std::uint32_t model;
			const auto* moves = MovesAt(L, model);
			if (!moves)
				return 0;
			Lua().pushnumber(L, moves->FlowOf(model));
			return 1;
		}

		/// Whether it's this realm's to say: in one process the server's
		bool Says(lua_State* L, Moves& moves)
		{
			if (Lua().toboolean(L, lua::UpvalueIndex(1)))
				moves.Serve();
			else if (moves.Served())
				return false;
			return true;
		}

		/// Move( model, height, flow, red, green, blue, material )
		int Move(lua_State* L)
		{
			const auto& api = Lua();
			std::uint32_t model;
			auto* moves = MovesAt(L, model);
			if (!moves || !Says(L, *moves))
				return 0;
			moves->Place(model, api.tonumber(L, 2), api.tonumber(L, 3));
			Look look;
			const std::array color{static_cast<float>(api.tonumber(L, 4)), static_cast<float>(api.tonumber(L, 5)), static_cast<float>(api.tonumber(L, 6))};
			if (color != std::array{255.0f, 255.0f, 255.0f})
				look.color = color;
			std::size_t length = 0;
			if (const char* material = api.type(L, 7) == lua::String ? api.tolstring(L, 7, &length) : nullptr)
				look.material.assign(material, length);
			moves->SetLook(model, std::move(look));
			return 0;
		}

		int Remove(lua_State* L)
		{
			std::uint32_t model;
			if (auto* moves = MovesAt(L, model); moves && Says(L, *moves))
				moves->Remove(model);
			return 0;
		}
	}

	std::expected<void, std::string> StartEntities(const lua::Api& api, lua_State* L, bool server)
	{
		const int top = api.gettop(L);
		if (api.loadbuffer(L, Source.data(), Source.size(), "gmx/liquids.lua", nullptr) == 0)
		{
			api.createtable(L, 0, 3);
			for (auto [name, function] : {std::pair{"FlowOf", &FlowOf}, std::pair{"Move", &Move}, std::pair{"Remove", &Remove}})
			{
				api.pushboolean(L, server);
				api.pushcclosure(L, function, 1);
				api.setfield(L, -2, name);
			}
			if (api.pcall(L, 1, 0, 0) == 0)
			{
				api.settop(L, top);
				return {};
			}
		}
		const char* why = api.tolstring(L, -1, nullptr);
		std::string error = why ? why : "?";
		api.settop(L, top);
		return std::unexpected(error);
	}
}
