#include "gmx/air/air_library.h"

#include "gmx/air/entities_lua.h"
#include "gmx/level/level.h"
#include "gmx/liquid/entities.h"
#include "gmx/log.h"
#include "gmx/lua/chunk_loader.h"
#include "gmx/lua/editor_play.h"
#include "gmx/lua/light_sensor.h"
#include "gmx/lua/userdata.h"
#include "gmx/math/transform.h"

#if defined(_WIN32)
#include "gmx/client/air.h"
#include "gmx/client/level_renderer.h"
#include "gmx/lua/light_proxy.h"
#include "gmx/client/water.h"
#endif

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>

namespace gmx::air
{
	namespace
	{
		using lua::lua_State;

		constexpr std::string_view InitChunk = "lua/includes/init.lua";
		constexpr const char* RealmField = "gmx.air";
		constexpr const char* StartName = "__GMX_StartAir";

		// upvalues of the functions
		constexpr int RealmValue = lua::UpvalueIndex(1);
		constexpr int VectorMetatable = lua::UpvalueIndex(2);
		/// physenv.GetAirDensity, or the sv_gravity ConVar
		constexpr int Source = lua::UpvalueIndex(3);

		const lua::Api& Lua()
		{
			return *lua::LoadedApi();
		}

		Realm RealmAt(lua_State* L, int index)
		{
			return static_cast<Realm>(static_cast<int>(Lua().tonumber(L, index)));
		}

		math::Vector3d CheckVector(lua_State* L, int index)
		{
			auto vector = lua::VectorRef::At(Lua(), L, index);
			if (!vector)
				Lua().typerror(L, index, "Vector");
			return vector->Get();
		}

		double PhysenvDensity(lua_State* L)
		{
			const auto& api = Lua();
			if (api.type(L, Source) != lua::Function)
				return world::UsualAirDensity;
			api.pushvalue(L, Source);
			api.call(L, 0, 1);
			double density = api.tonumber(L, -1);
			api.settop(L, -2);
			return density;
		}

		int GetAirDensityAtPos(lua_State* L)
		{
			auto position = CheckVector(L, 1);
			double physenv = PhysenvDensity(L);
			Lua().pushnumber(L, world::AirDensityAt(HeavensNow(RealmAt(L, RealmValue)), position, physenv));
			return 1;
		}

		int GetAirVelocityAtPos(lua_State* L)
		{
			auto position = CheckVector(L, 1);
			lua::PushVector(Lua(), L, world::AirVelocityAt(HeavensNow(RealmAt(L, RealmValue)), position), VectorMetatable);
			return 1;
		}

		int GetGravityAtPos(lua_State* L)
		{
			const auto& api = Lua();
			CheckVector(L, 1);
			double gravity = 0.0;
			if (api.type(L, Source) == lua::Userdata)
			{
				api.pushvalue(L, Source);
				api.getfield(L, -1, "GetFloat");
				api.insert(L, -2);
				api.call(L, 1, 1);
				gravity = api.tonumber(L, -1);
			}
			lua::PushVector(api, L, {0.0, 0.0, -gravity}, VectorMetatable);
			return 1;
		}

		int HandleAt(lua_State* L, int index)
		{
			auto handle = lua::EntityHandleAt(Lua(), L, index);
			return handle && *handle != 0xFFFFFFFF ? static_cast<int>(*handle) : 0;
		}

		std::string TextAt(const lua::Api& api, lua_State* L, int index)
		{
			std::size_t length = 0;
			const char* text = api.tolstring(L, index, &length);
			return text ? std::string(text, length) : std::string();
		}

		/// Describe( entity, kind, now, parent, star, since, position, angles, a value for each key )
		int Describe(lua_State* L)
		{
			const auto& api = Lua();
			auto kind = static_cast<std::size_t>(api.tonumber(L, 2));
			int id = HandleAt(L, 1);
			if (kind >= world::HeavenKinds.size() || !id)
				return 0;
			auto part = world::UsualPart(world::HeavenKinds[kind]);
			part.id = id;
			part.parent = HandleAt(L, 4);
			part.star = HandleAt(L, 5);
			part.since = api.tonumber(L, 6);
			part.place = math::AngleMatrix(lua::AngleAt(api, L, 8).value_or(math::Angle{}), CheckVector(L, 7));
			auto keys = world::KeysOf(part.kind);
			for (std::size_t i = 0; i < keys.size(); ++i)
			{
				int at = 9 + static_cast<int>(i);
				if (auto vector = lua::VectorRef::At(api, L, at))
					part.values[i] = vector->Get() * (keys[i].type == world::HeavenKeyType::Color ? 255.0 : 1.0);
				else if (api.type(L, at) == lua::Boolean)
					part.values[i] = {api.toboolean(L, at) ? 1.0 : 0.0, 0.0, 0.0};
				else if (api.type(L, at) == lua::Number)
					part.values[i] = {api.tonumber(L, at), 0.0, 0.0};
				else if (api.type(L, at) == lua::String)
					part.text = TextAt(api, L, at);
			}
			SetPart(RealmAt(L, RealmValue), part, api.tonumber(L, 3));
			return 0;
		}

		int Forget(lua_State* L)
		{
			RemovePart(RealmAt(L, RealmValue), HandleAt(L, 1));
			return 0;
		}

		int Time(lua_State* L)
		{
			SetTime(RealmAt(L, RealmValue), Lua().tonumber(L, 1));
			return 0;
		}

		int DrawWater(lua_State*)
		{
#if defined(_WIN32)
			client::DrawWater();
#endif
			return 0;
		}

		int DrawClouds(lua_State*)
		{
#if defined(_WIN32)
			client::DrawClouds();
#endif
			return 0;
		}

		int SunHeight(lua_State* L)
		{
			if (const auto height = world::StarHeightAt(HeavensNow(Realm::Server), CheckVector(L, 1)))
				Lua().pushnumber(L, *height);
			else
				Lua().pushnil(L);
			return 1;
		}

		int TickInterval(lua_State* L)
		{
			SetTickInterval(Lua().tonumber(L, 1));
			return 0;
		}

		int Outside(lua_State* L)
		{
			Lua().pushnumber(L, OutsideAir(RealmAt(L, RealmValue)));
			return 1;
		}

		int SetOutside(lua_State* L)
		{
			SetOutsideAir(RealmAt(L, RealmValue), Lua().tonumber(L, 1));
			return 0;
		}

		/// light_environment's hour and minutes a day, where that's the day cycle a map has
		int MapCycle(lua_State* L)
		{
			auto level = level::CurrentLevel();
			if (!level)
				return 0;
			for (const auto& entity : world::ParseKeyValueBlocks(level->entities))
			{
				if (entity.Get("classname") != "light_environment")
					continue;
				double minutes = entity.Number("daycycle").value_or(0.0);
				if (!(minutes > 0.0))
					return 0;
				Lua().pushnumber(L, entity.Number("timeofday").value_or(12.0));
				Lua().pushnumber(L, minutes);
				return 2;
			}
			return 0;
		}

		/// gmx[name] = function, with the realm, the Vector metatable and what's at source
		void PutInGmx(const lua::Api& api, lua_State* L, const char* name, lua::CFunction function, int source)
		{
			int top = api.gettop(L);
			api.getfield(L, lua::GlobalsIndex, "gmx");
			api.pushvalue(L, RealmValue);
			api.getfield(L, lua::RegistryIndex, "Vector");
			api.pushvalue(L, source);
			api.pushcclosure(L, function, 3);
			api.setfield(L, -2, name);
			api.settop(L, top);
		}

		/// Install( physenv.GetAirDensity, GetConVar( "sv_gravity" ) )
		int Install(lua_State* L)
		{
			const auto& api = Lua();
			api.settop(L, 2);
			PutInGmx(api, L, "GetAirDensityAtPos", &GetAirDensityAtPos, 1);
			PutInGmx(api, L, "GetAirVelocityAtPos", &GetAirVelocityAtPos, 1);
			PutInGmx(api, L, "GetGravityAtPos", &GetGravityAtPos, 2);
			return 0;
		}

		const char* NameOf(world::HeavenKeyType type)
		{
			switch (type)
			{
			case world::HeavenKeyType::Number:
				return "Number";
			case world::HeavenKeyType::Whole:
				return "Whole";
			case world::HeavenKeyType::Flag:
				return "Flag";
			case world::HeavenKeyType::Color:
				return "Color";
			case world::HeavenKeyType::Vector:
				return "Vector";
			case world::HeavenKeyType::Text:
				return "Text";
			}
			return "";
		}

		void PushText(const lua::Api& api, lua_State* L, std::string_view text)
		{
			api.pushlstring(L, text.data(), text.size());
		}

		/// { { name = "gmx_atmosphere", kind = 0, keys = { { name = , method = , kind = , usual = Vector }, ... } }, ... }
		void PushClasses(const lua::Api& api, lua_State* L)
		{
			api.createtable(L, static_cast<int>(world::HeavenKinds.size()), 0);
			for (std::size_t k = 0; k < world::HeavenKinds.size(); ++k)
			{
				api.createtable(L, 0, 3);
				PushText(api, L, world::ClassOf(world::HeavenKinds[k]));
				api.setfield(L, -2, "name");
				api.pushnumber(L, static_cast<double>(k));
				api.setfield(L, -2, "kind");
				auto keys = world::KeysOf(world::HeavenKinds[k]);
				api.createtable(L, static_cast<int>(keys.size()), 0);
				for (std::size_t i = 0; i < keys.size(); ++i)
				{
					api.createtable(L, 0, 4);
					PushText(api, L, keys[i].name);
					api.setfield(L, -2, "name");
					PushText(api, L, keys[i].method);
					api.setfield(L, -2, "method");
					api.pushstring(L, NameOf(keys[i].type));
					api.setfield(L, -2, "kind");
					api.getfield(L, lua::RegistryIndex, "Vector");
					lua::PushVector(api, L, keys[i].usual, api.gettop(L));
					api.setfield(L, -3, "usual");
					api.settop(L, -2);
					api.rawseti(L, -2, static_cast<int>(i) + 1);
				}
				api.setfield(L, -2, "keys");
				api.rawseti(L, -2, static_cast<int>(k) + 1);
			}
		}

#if defined(_WIN32)
		int LightNamed(lua_State* L)
		{
			const auto& api = Lua();
			std::size_t length = 0;
			const char* name = api.tolstring(L, 1, &length);
			if (const auto light = name ? client::LightNamed({name, length}) : std::nullopt)
				api.pushnumber(L, *light);
			else
				api.pushnil(L);
			return 1;
		}
#endif

		int Start(lua_State* L)
		{
			const auto& api = Lua();
			api.pushnil(L);
			api.setfield(L, lua::GlobalsIndex, StartName);
			if (auto started = StartAirLua(api, L); !started)
				Log::Error("atmospheres: {}", started.error());
			api.getfield(L, lua::RegistryIndex, RealmField);
			const bool server = RealmAt(L, -1) == Realm::Server;
			api.settop(L, -2);
			if (auto started = liquid::StartEntities(api, L, server); !started)
				Log::Error("liquids: {}", started.error());
			if (server)
			{
				if (auto started = lua::StartLightSensor(api, L, &SunHeight); !started)
					Log::Error("the light sensor: {}", started.error());
				if (auto started = lua::StartEditorPlay(api, L); !started)
					Log::Error("the editor's play: {}", started.error());
			}
#if defined(_WIN32)
			else if (auto started = lua::StartLightProxy(api, L, &LightNamed); !started)
				Log::Error("the light proxy: {}", started.error());
#endif
			return 0;
		}

		std::optional<std::string> InitRewriter(lua_State* L, std::string_view chunk, std::string_view source)
		{
			if (!chunk.ends_with(InitChunk) || !lua::LoadedApi())
				return std::nullopt;
			const auto& api = Lua();
			int top = api.gettop(L);
			api.getfield(L, lua::RegistryIndex, RealmField);
			bool ours = api.type(L, -1) == lua::Number;
			api.settop(L, top);
			if (!ours)
				return std::nullopt;
			api.pushcclosure(L, &Start, 0);
			api.setfield(L, lua::GlobalsIndex, StartName);
			return std::string(source) + "\n" + StartName + "()\n";
		}
	}

	void InstallAirLibrary(const lua::Api& api, lua::lua_State* L, Realm realm)
	{
		ForgetHeavens(realm);
		api.pushnumber(L, static_cast<double>(realm));
		api.setfield(L, lua::RegistryIndex, RealmField);
	}

	std::expected<void, std::string> StartAirLua(const lua::Api& api, lua::lua_State* L)
	{
		int top = api.gettop(L);
		auto failed = [&]() -> std::expected<void, std::string> {
			const char* why = api.tolstring(L, -1, nullptr);
			std::string error = why ? why : "?";
			api.settop(L, top);
			return std::unexpected(error);
		};
		if (api.loadbuffer(L, EntitiesLua.data(), EntitiesLua.size(), "gmx/entities.lua", nullptr) != 0)
			return failed();
		api.createtable(L, 0, 11);
		int natives = api.gettop(L);
		for (auto [name, function] : {std::pair{"Describe", &Describe}, std::pair{"Forget", &Forget}, std::pair{"Time", &Time},
				 std::pair{"TickInterval", &TickInterval}, std::pair{"Outside", &Outside}, std::pair{"SetOutside", &SetOutside},
				 std::pair{"MapCycle", &MapCycle}, std::pair{"Install", &Install}, std::pair{"DrawWater", &DrawWater}, std::pair{"DrawClouds", &DrawClouds}})
		{
			api.getfield(L, lua::RegistryIndex, RealmField);
			api.pushcclosure(L, function, 1);
			api.setfield(L, natives, name);
		}
		PushClasses(api, L);
		api.setfield(L, natives, "classes");
		if (api.pcall(L, 1, 0, 0) != 0)
			return failed();
		api.settop(L, top);
		return {};
	}

	std::expected<void, std::string> AirLuaPatch::Apply(const ModuleImage&)
	{
		lua::AddChunkRewriter(&InitRewriter);
		return {};
	}
}
