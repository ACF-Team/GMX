#pragma once

#include "gmx/air/heavens_now.h"
#include "gmx/lua/lua_api.h"
#include "gmx/patching/patch.h"

#include <expected>
#include <string>

// What Lua has of the air: gmx.GetAirDensityAtPos, GetAirVelocityAtPos and GetGravityAtPos, and the gmx_atmosphere
// entities with the day and night functions (air/entities_lua.h), on GMX servers and their clients

namespace gmx::air
{
	/// For a Lua state that has just been made and has the gmx table. The rest comes at the end of includes/init.lua
	void InstallAirLibrary(const lua::Api& api, lua::lua_State* L, Realm realm);

	/// Runs the entities' Lua and puts the functions in the gmx table. For a state InstallAirLibrary was called for
	std::expected<void, std::string> StartAirLua(const lua::Api& api, lua::lua_State* L);

	class AirLuaPatch final : public Patch
	{
	public:
		std::string_view Name() const override { return "lua atmospheres"; }
		std::string_view Module() const override { return "lua_shared.dll"; }
		std::expected<void, std::string> Apply(const ModuleImage& image) override;
	};
}
