#pragma once

#include <string_view>

// The gmx_atmosphere entities and the gmx table's day and night. Run with a table of functions and the entities' keys
// (air/air_library.cpp) once scripted_ents is there, on the server and on its clients

namespace gmx::air
{
	inline constexpr std::string_view EntitiesLua = R"lua(
local native = ...
local SERVER, CLIENT = SERVER, CLIENT
local IsValid, CurTime, unpack = IsValid, CurTime, unpack

local varTypes = { Number = "Float", Whole = "Int", Flag = "Bool", Color = "Vector", Vector = "Vector", Text = "String" }

-- a map's text, or anything Lua sets
local function read( kind, value )
	if ( kind == "Text" ) then return isstring( value ) && value || nil end
	if ( kind == "Flag" ) then return tobool( value ) end
	if ( kind == "Number" || kind == "Whole" ) then return tonumber( value ) end
	if ( isvector( value ) ) then return value end
	if ( kind == "Color" && istable( value ) && value.r ) then return Vector( value.r, value.g, value.b ) / 255 end
	if ( !isstring( value ) ) then return end
	local x, y, z = string.match( value, "^%s*(%S+)%s+(%S+)%s+(%S+)" )
	x, y, z = tonumber( x ), tonumber( y ), tonumber( z )
	if ( !z ) then return end
	return Vector( x, y, z ) / ( kind == "Color" && 255 || 1 )
end

local expected = { Number = "number", Whole = "number", Flag = "boolean", Color = "Color or Vector", Vector = "Vector", Text = "string" }
local function check( kind, value, name )
	if ( kind == "Flag" && !isbool( value ) ) then value = nil end
	if ( ( kind == "Number" || kind == "Whole" ) && !isnumber( value ) ) then value = nil end
	if ( ( kind == "Color" || kind == "Vector" ) && isstring( value ) ) then value = nil end
	if ( value != nil ) then value = read( kind, value ) end
	if ( value == nil ) then error( "bad argument #1 to '" .. name .. "' (" .. expected[ kind ] .. " expected)", 3 ) end
	return value
end

-- env_sun's sprite is a second sun where the sky has stars of its own
local spritesOff, looking = {}, false
local function lookAtSprites()
	if ( looking ) then return end
	looking = true
	timer.Simple( 0, function()
		looking = false
		local sky = #ents.FindByClass( "gmx_space" ) > 0
		for _, air in ipairs( ents.FindByClass( "gmx_atmosphere" ) ) do sky = sky || air:GetVisual() end
		for _, sun in ipairs( ents.FindByClass( "env_sun" ) ) do
			if ( sky != ( spritesOff[ sun ] || false ) ) then
				spritesOff[ sun ] = sky || nil
				sun:Fire( sky && "TurnOff" || "TurnOn" )
			end
		end
	end )
end

-- An entity's own functions come before a class's of the same name, whatever that has
local function makeClass( class )
	local ENT = {
		Type = "anim",
		Base = "base_anim",
		PrintName = class.name,
		Category = "GMX",
		Spawnable = false,
		AdminOnly = true
	}
	local byName, getters, values = {}, {}, {}
	for i, key in ipairs( class.keys ) do
		byName[ key.name ] = key
		key.usualValue = key.kind == "Flag" && key.usual.x != 0
			|| ( key.kind == "Number" || key.kind == "Whole" ) && key.usual.x
			|| key.kind == "Color" && key.usual / 255
			|| key.kind == "Vector" && key.usual || key.kind == "Text" && "" || false
	end
	local count = #class.keys

	function ENT:SetupDataTables()
		local slots = {}
		for _, key in ipairs( class.keys ) do
			local varType = varTypes[ key.kind ]
			slots[ varType ] = ( slots[ varType ] || -1 ) + 1
			self:NetworkVar( varType, slots[ varType ], key.method )
			if ( SERVER ) then self[ "Set" .. key.method ]( self, key.usualValue ) end
		end
		if ( self.SetupMore ) then self:SetupMore( slots ) end
		if ( !SERVER ) then return end
		for _, key in ipairs( class.keys ) do
			local name = "Set" .. key.method
			local set = self[ name ]
			self[ name ] = function( ent, value )
				set( ent, check( key.kind, value, name ) )
				ent:Describe()
			end
		end
		if ( self.WrapMore ) then self:WrapMore() end
	end

	for i, key in ipairs( class.keys ) do getters[ i ] = "Get" .. key.method end

	-- what it is now, for drag, the gmx table and the renderer
	function ENT:Describe()
		if ( SERVER ) then
			if ( !self.Described ) then return end
			lookAtSprites()
		end
		for i = 1, count do values[ i ] = self[ getters[ i ] ]( self ) end
		local star, since = NULL, 0
		if ( self.StarAndSince ) then star, since = self:StarAndSince() end
		native.Describe( self, class.kind, CurTime(), self:GetParent(), star, since, self:GetPos(), self:GetAngles(), unpack( values, 1, count ) )
	end

	function ENT:UpdateTransmitState() return TRANSMIT_ALWAYS end
	function ENT:OnRemove()
		native.Forget( self )
		if ( SERVER ) then lookAtSprites() end
	end

	if ( SERVER ) then
		function ENT:Initialize()
			-- without a model it wouldn't move smoothly on clients
			self:SetModel( "models/props_junk/popcan01a.mdl" )
			self:SetSolid( SOLID_NONE )
			self:SetMoveType( MOVETYPE_NONE )
			self:DrawShadow( false )
			self.Described = true
			self:Describe()
		end

		function ENT:KeyValue( name, value )
			local key = byName[ string.lower( name ) ]
			if ( key ) then value = read( key.kind, value ) end
			if ( key && value != nil ) then
				self[ "Set" .. key.method ]( self, value )
			elseif ( self.KeyValueMore ) then
				self:KeyValueMore( string.lower( name ), value )
			end
		end

		-- SetDensity and the like from a map's outputs
		function ENT:AcceptInput( name, activator, caller, data )
			local key = byName[ string.match( string.lower( name ), "^set(.+)" ) || "" ]
			local value = key && read( key.kind, data )
			if ( value == nil || !key ) then return end
			self[ "Set" .. key.method ]( self, value )
			return true
		end
	else
		function ENT:Draw() end
		function ENT:Think() self:Describe() end
	end

	return ENT
end

-- gmx_day_cycle keeps the hour it was at one moment, and it's worked out from there
local function cycleMethods( ENT )
	function ENT:SetupMore( slots )
		self:NetworkVar( "Float", slots.Float + 1, "Since" )
		self:NetworkVar( "Entity", 0, "Star" )
		if ( !SERVER ) then return end
		self:SetSince( CurTime() )
	end

	local function hourAt( ent, hour, now )
		local minutes = ent:GetDayLength()
		if ( ent:GetRunning() && minutes > 0 ) then hour = hour + ( now - ent:GetSince() ) / ( minutes * 60 ) * 24 end
		return hour % 24
	end

	function ENT:WrapMore()
		local setHour, setLength, setRunning, setStar, restore = self.SetTimeOfDay, self.SetDayLength, self.SetRunning, self.SetStar, self.RestoreNetworkVars
		local function from( ent, hour )
			ent:SetSince( CurTime() )
			setHour( ent, hour )
		end
		self.SetTimeOfDay = function( ent, hour )
			from( ent, check( "Number", hour, "SetTimeOfDay" ) % 24 )
		end
		self.SetDayLength = function( ent, minutes )
			check( "Number", minutes, "SetDayLength" )
			from( ent, ent:GetTimeOfDay() )
			setLength( ent, minutes )
		end
		self.SetRunning = function( ent, running )
			check( "Flag", running, "SetRunning" )
			from( ent, ent:GetTimeOfDay() )
			setRunning( ent, running )
		end
		self.SetStar = function( ent, star )
			ent.StarName = nil
			setStar( ent, star )
			ent:Describe()
		end
		self.RestoreNetworkVars = function( ent, vars )
			restore( ent, vars )
			if ( vars && vars.TimeOfDay ) then ent:SetTimeOfDay( vars.TimeOfDay ) end
		end
	end

	local setup = ENT.SetupDataTables
	function ENT:SetupDataTables()
		setup( self )
		local raw = self.GetTimeOfDay
		self.GetHour = raw
		self.GetTimeOfDay = function( ent ) return hourAt( ent, raw( ent ), CurTime() ) end
	end

	-- its GetTimeOfDay is the hour now
	function ENT:StarAndSince() return self:GetStar(), CurTime() end

	function ENT:PreEntityCopy() self:SetTimeOfDay( self:GetTimeOfDay() ) end

	if ( SERVER ) then
		function ENT:KeyValueMore( name, value )
			if ( name == "star" && value != "" ) then self.StarName = value end
		end

		function ENT:Think()
			native.Time( CurTime() )
			if ( self.StarName ) then
				local star = ents.FindByName( self.StarName )[ 1 ]
				if ( IsValid( star ) ) then self:SetStar( star ) end
			end
			self:NextThink( CurTime() )
			return true
		end
	end
end

for _, class in ipairs( native.classes ) do
	local ENT = makeClass( class )
	if ( class.name == "gmx_day_cycle" ) then cycleMethods( ENT ) end
	scripted_ents.Register( ENT, class.name )
end

native.Install( physenv && physenv.GetAirDensity, GetConVar( "sv_gravity" ) )

-- Day and night

local dayCycle
function gmx.GetDayCycle()
	-- one that's removed is there until the tick's end
	if ( !IsValid( dayCycle ) || SERVER && dayCycle:IsMarkedForDeletion() ) then dayCycle = ents.FindByClass( "gmx_day_cycle" )[ 1 ] || NULL end
	return dayCycle
end

function gmx.GetTimeOfDay()
	local cycle = gmx.GetDayCycle()
	if ( IsValid( cycle ) ) then return cycle:GetTimeOfDay() end
end

function gmx.GetDayLength()
	local cycle = gmx.GetDayCycle()
	return IsValid( cycle ) && cycle:GetDayLength() || 0
end

function gmx.IsDayRunning()
	local cycle = gmx.GetDayCycle()
	return IsValid( cycle ) && cycle:GetRunning() && cycle:GetDayLength() > 0
end

function gmx.GetAirDensityScale() return native.Outside() end

if ( SERVER ) then
	-- the map's, or one that stands still
	local function cycleToSet()
		local cycle = gmx.GetDayCycle()
		if ( IsValid( cycle ) ) then return cycle end
		cycle = ents.Create( "gmx_day_cycle" )
		cycle:SetRunning( false )
		cycle:Spawn()
		dayCycle = cycle
		return cycle
	end

	function gmx.SetTimeOfDay( hour )
		check( "Number", hour, "SetTimeOfDay" )
		cycleToSet():SetTimeOfDay( hour )
	end

	function gmx.SetDayLength( minutes )
		check( "Number", minutes, "SetDayLength" )
		cycleToSet():SetDayLength( minutes )
	end

	function gmx.SetDayRunning( running )
		check( "Flag", running, "SetDayRunning" )
		cycleToSet():SetRunning( running )
	end

	function gmx.SetAirDensityScale( scale )
		check( "Number", scale, "SetAirDensityScale" )
		native.SetOutside( scale )
		SetGlobal2Float( "gmx_airdensity", scale )
	end

	native.TickInterval( engine.TickInterval() )

	-- light_environment's day cycle, where the map has no gmx_day_cycle
	local function mapCycle()
		local hour, minutes = native.MapCycle()
		if ( !hour || IsValid( gmx.GetDayCycle() ) ) then return end
		local cycle = ents.Create( "gmx_day_cycle" )
		cycle:SetDayLength( minutes )
		cycle:SetTimeOfDay( hour + CurTime() / ( minutes * 60 ) * 24 )
		cycle:Spawn()
	end
	hook.Add( "InitPostEntity", "gmx.daycycle", mapCycle )
	hook.Add( "PostCleanupMap", "gmx.daycycle", mapCycle )
	hook.Add( "PostCleanupMap", "gmx.sprites", lookAtSprites )
else
	hook.Add( "Think", "gmx.air", function()
		native.Time( CurTime() )
		local scale = GetGlobal2Float( "gmx_airdensity", -1 )
		if ( scale >= 0 ) then native.SetOutside( scale ) end
	end )

	-- over all that isn't see-through, the clouds in the player's own view alone
	hook.Add( "PostDrawOpaqueRenderables", "gmx.clouds", function( depth, _, sky )
		if ( depth || sky ) then return end
		native.DrawWater()
		if ( render.GetRenderTarget() ) then return end
		native.DrawClouds()
	end )
end
)lua";
}
