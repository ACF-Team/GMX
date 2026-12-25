#include "gmx/lua/editor_play.h"

#include <string_view>

namespace gmx::lua
{
	namespace
	{
		constexpr std::string_view Source = R"lua(
local Name = "gmx_play.txt"
if ( game.IsDedicated() ) then return end
local text = file.Read( Name, "DATA" )
if ( !text ) then return end
local map, x, y, z, pitch, yaw = string.match( text, "^(%S+) (%S+) (%S+) (%S+) (%S+) (%S+)" )
x, y, z, pitch, yaw = tonumber( x ), tonumber( y ), tonumber( z ), tonumber( pitch ), tonumber( yaw )
if ( !yaw || map != string.lower( game.GetMap() ) ) then return end
file.Delete( Name )

hook.Add( "PlayerSpawn", "gmx_play", function( ply )
	if ( !game.SinglePlayer() && !ply:IsListenServerHost() ) then return end
	hook.Remove( "PlayerSpawn", "gmx_play" )
	-- after the gamemode has put them somewhere
	timer.Simple( 0, function()
		if ( !IsValid( ply ) ) then return end
		local feet = Vector( x, y, z ) - ply:GetViewOffset()
		local mins, maxs = ply:GetHull()
		local down = util.TraceHull( { start = feet, endpos = feet - Vector( 0, 0, 128 ), mins = mins, maxs = maxs, mask = MASK_PLAYERSOLID, filter = ply } )
		if ( down.StartSolid || !down.Hit ) then
			ply:SetMoveType( MOVETYPE_NOCLIP )
			ply:SetPos( feet )
		else
			ply:SetPos( down.HitPos )
		end
		ply:SetLocalVelocity( vector_origin )
		ply:SetEyeAngles( Angle( pitch, yaw, 0 ) )
	end )
end )
)lua";
	}

	std::expected<void, std::string> StartEditorPlay(const Api& api, lua_State* L)
	{
		const int top = api.gettop(L);
		if (api.loadbuffer(L, Source.data(), Source.size(), "gmx/editor_play.lua", nullptr) != 0 || api.pcall(L, 0, 0, 0) != 0)
		{
			const char* why = api.tolstring(L, -1, nullptr);
			std::string error = why ? why : "?";
			api.settop(L, top);
			return std::unexpected(error);
		}
		api.settop(L, top);
		return {};
	}
}
