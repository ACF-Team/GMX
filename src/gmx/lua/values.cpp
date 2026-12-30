#include "gmx/lua/values.h"

#include <functional>
#include <map>

namespace gmx::lua
{
	namespace
	{
		std::map<std::string, double, std::less<>> shown;

		/// Show( name, value ), or none of them any more without a name
		int Show(lua_State* L)
		{
			const auto& api = *LoadedApi();
			std::size_t length = 0;
			if (api.type(L, 1) != String)
				shown.clear();
			else if (const char* name = api.tolstring(L, 1, &length))
				shown.insert_or_assign(std::string(name, length), api.tonumber(L, 2));
			return 0;
		}

		constexpr std::string_view Source = R"lua(
local sunHeight, show = ...
local SERVER, CLIENT = SERVER, CLIENT
local IsValid, CurTime = IsValid, CurTime

-- The values there are

local values = {}

local function valueOf( ent )
	local from, to, seconds = ent:GetFrom(), ent:GetTo(), ent:GetSeconds()
	local part = seconds > 0 && math.Clamp( ( CurTime() - ent:GetSince() ) / seconds, 0, 1 ) || 1
	return from + ( to - from ) * part
end

-- of those with the same name the one that changed last counts
local function find( name )
	local found
	for ent in pairs( values ) do
		if ( !IsValid( ent ) ) then
			values[ ent ] = nil
		elseif ( ent:GetValueName() == name && ( !found || ent:GetSince() > found:GetSince() ) ) then
			found = ent
		end
	end
	return found
end

function gmx.GetValue( name )
	local ent = find( name )
	return ent && valueOf( ent )
end

local VALUE = {
	Type = "anim",
	Base = "base_anim",
	PrintName = "gmx_value",
	Category = "GMX",
	Spawnable = false,
	AdminOnly = true
}

function VALUE:SetupDataTables()
	self:NetworkVar( "String", 0, "ValueName" )
	self:NetworkVar( "Float", 0, "From" )
	self:NetworkVar( "Float", 1, "To" )
	self:NetworkVar( "Float", 2, "Since" )
	self:NetworkVar( "Float", 3, "Seconds" )
	values[ self ] = true
end

function VALUE:GetValue() return valueOf( self ) end
function VALUE:UpdateTransmitState() return TRANSMIT_ALWAYS end
function VALUE:OnRemove() values[ self ] = nil end

if ( SERVER ) then
	VALUE.On = 1
	VALUE.Takes = 0

	function VALUE:Initialize()
		self:SetSolid( SOLID_NONE )
		self:SetMoveType( MOVETYPE_NONE )
		self:DrawShadow( false )
	end

	-- a change while another runs goes on from where that is
	function VALUE:SetValue( value, seconds )
		self:SetFrom( valueOf( self ) )
		self:SetTo( value )
		self:SetSeconds( math.max( seconds || self.Takes, 0 ) )
		self:SetSince( CurTime() )
	end

	function VALUE:KeyValue( name, value )
		name = string.lower( name )
		local number = tonumber( value )
		if ( name == "targetname" ) then
			self:SetValueName( value )
		elseif ( name == "value" && number ) then
			self:SetValue( number, 0 )
		elseif ( name == "on" && number ) then
			self.On = number
		elseif ( name == "seconds" && number ) then
			self.Takes = number
		end
	end

	function VALUE:AcceptInput( name, activator, caller, data )
		name = string.lower( name )
		local number = tonumber( data )
		if ( name == "turnon" || name == "toggle" && self:GetTo() == 0 ) then
			self:SetValue( self.On )
		elseif ( name == "turnoff" || name == "toggle" ) then
			self:SetValue( 0 )
		elseif ( name == "setvalue" && number ) then
			self:SetValue( number )
		elseif ( name == "setseconds" && number ) then
			self.Takes = number
		else
			return
		end
		return true
	end

	function gmx.SetValue( name, value, seconds )
		if ( !isstring( name ) ) then error( "bad argument #1 to 'SetValue' (string expected)", 2 ) end
		if ( !isnumber( value ) ) then error( "bad argument #2 to 'SetValue' (number expected)", 2 ) end
		local ent = find( name )
		if ( !ent ) then
			ent = ents.Create( "gmx_value" )
			ent:SetName( name )
			ent:SetValueName( name )
			ent:Spawn()
		end
		ent:SetValue( value, seconds || 0 )
	end
else
	function VALUE:Draw() end
end

scripted_ents.Register( VALUE, "gmx_value" )

-- Night and day

if ( SERVER ) then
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
	return
end

-- what's drawn without Lua goes by them too
hook.Add( "PreRender", "gmx.values", function()
	show()
	for ent in pairs( values ) do
		if ( IsValid( ent ) ) then
			local name = ent:GetValueName()
			if ( find( name ) == ent ) then show( name, valueOf( ent ) ) end
		end
	end
end )

-- Materials: "GMXValue" { "name" "city_lights" "resultVar" "$gmx_glowamount" }

matproxy.Add( {
	name = "GMXValue",
	init = function( self, material, keys )
		local low = {}
		for key, value in pairs( keys ) do low[ string.lower( key ) ] = value end
		self.Value = low.name || ""
		self.Var = low.resultvar || ""
		self.Scale = tonumber( low.scale ) || 1
		self.Offset = tonumber( low.offset ) || 0
		local was = material:GetString( self.Var ) || ""
		self.Kind = self.Var == "$frame" && "Int" || string.match( was, "^%s*[%[{]" ) && "Vector" || "Float"
	end,
	bind = function( self, material )
		-- as if it weren't there without a value of that name
		local value = ( gmx.GetValue( self.Value ) || 1 ) * self.Scale + self.Offset
		if ( self.Kind == "Int" ) then
			material:SetInt( self.Var, math.floor( value + 0.5 ) )
		elseif ( self.Kind == "Vector" ) then
			material:SetVector( self.Var, Vector( value, value, value ) )
		else
			material:SetFloat( self.Var, value )
		end
	end
} )
)lua";
	}

	std::optional<double> ShownValue(std::string_view name)
	{
		const auto at = shown.find(name);
		return at == shown.end() ? std::nullopt : std::optional(at->second);
	}

	std::expected<void, std::string> StartValues(const Api& api, lua_State* L, CFunction sunHeight)
	{
		const int top = api.gettop(L);
		auto run = [&] {
			if (api.loadbuffer(L, Source.data(), Source.size(), "gmx/values.lua", nullptr) != 0)
				return false;
			api.pushcclosure(L, sunHeight, 0);
			api.pushcclosure(L, &Show, 0);
			return api.pcall(L, 2, 0, 0) == 0;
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
