#include "gmx/lua/light_sensor.h"

#include <string_view>

namespace gmx::lua
{
	namespace
	{
		constexpr std::string_view Source = R"lua(
local sunHeight = ...
local IsValid, CurTime = IsValid, CurTime

local SENSOR = {
	Type = "point",
	Base = "base_point",
	Dark = -2,
	Light = 2,
	Enabled = true
}

-- from the sky's, or where it's only env_sun's
local function heightAt( ent )
	if ( #ents.FindByClass( "gmx_star" ) == 0 && !IsValid( gmx.GetDayCycle() ) ) then
		local sun = ents.FindByClass( "env_sun" )[ 1 ]
		local way = IsValid( sun ) && sun:GetInternalVariable( "m_vDirection" )
		if ( isvector( way ) && way:LengthSqr() > 0.25 ) then return math.deg( math.asin( math.Clamp( way:GetNormalized().z, -1, 1 ) ) ) end
	end
	return sunHeight( ent:GetPos() )
end

function SENSOR:Check( again )
	local height = heightAt( self )
	if ( !height ) then return end
	local dark = self.IsDark
	if ( height <= self.Dark ) then
		dark = true
	elseif ( height >= self.Light ) then
		dark = false
	elseif ( dark == nil ) then
		dark = height * 2 < self.Dark + self.Light
	end
	if ( dark == self.IsDark && !again ) then return end
	self.IsDark = dark
	self:TriggerOutput( dark && "OnDark" || "OnLight", self )
end

function SENSOR:Think()
	if ( self.Enabled ) then self:Check() end
	self:NextThink( CurTime() + 0.25 )
	return true
end

function SENSOR:KeyValue( name, value )
	name = string.lower( name )
	if ( name == "dark" ) then
		self.Dark = tonumber( value ) || self.Dark
	elseif ( name == "light" ) then
		self.Light = tonumber( value ) || self.Light
	elseif ( name == "startdisabled" ) then
		self.Enabled = !tobool( value )
	elseif ( name == "ondark" ) then
		self:StoreOutput( "OnDark", value )
	elseif ( name == "onlight" ) then
		self:StoreOutput( "OnLight", value )
	end
end

function SENSOR:AcceptInput( name )
	name = string.lower( name )
	if ( name == "enable" ) then
		self.Enabled = true
	elseif ( name == "disable" ) then
		self.Enabled = false
	elseif ( name == "test" ) then
		self:Check( true )
	else
		return
	end
	return true
end

scripted_ents.Register( SENSOR, "gmx_light_sensor" )
)lua";
	}

	std::expected<void, std::string> StartLightSensor(const Api& api, lua_State* L, CFunction sunHeight)
	{
		const int top = api.gettop(L);
		auto run = [&] {
			if (api.loadbuffer(L, Source.data(), Source.size(), "gmx/light_sensor.lua", nullptr) != 0)
				return false;
			api.pushcclosure(L, sunHeight, 0);
			return api.pcall(L, 1, 0, 0) == 0;
		};
		if (!run())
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
