#include "gmx/lua/light_proxy.h"

#include <string_view>

namespace gmx::lua
{
	namespace
	{
		constexpr std::string_view Source = R"lua(
local lightNamed = ...

matproxy.Add( {
	name = "GMXLight",
	init = function( self, material, keys )
		local low = {}
		for key, value in pairs( keys ) do low[ string.lower( key ) ] = value end
		self.Light = tostring( low.name || "" )
		self.Var = low.resultvar || ""
		self.Scale = tonumber( low.scale ) || 1
		self.Offset = tonumber( low.offset ) || 0
		local was = material:GetString( self.Var ) || ""
		self.Kind = self.Var == "$frame" && "Int" || string.match( was, "^%s*[%[{]" ) && "Vector" || "Float"
	end,
	bind = function( self, material )
		-- on where no light has that name
		local value = ( lightNamed( self.Light ) || 1 ) * self.Scale + self.Offset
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

	std::expected<void, std::string> StartLightProxy(const Api& api, lua_State* L, CFunction lightNamed)
	{
		const int top = api.gettop(L);
		auto run = [&] {
			if (api.loadbuffer(L, Source.data(), Source.size(), "gmx/light_proxy.lua", nullptr) != 0)
				return false;
			api.pushcclosure(L, lightNamed, 0);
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
