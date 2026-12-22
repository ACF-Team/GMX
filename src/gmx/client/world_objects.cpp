#include "gmx/client/world_objects.h"

#include "gmx/engine/double_queries.h"
#include "gmx/lua/userdata.h"
#include "gmx/mirror/mirror.h"
#include "gmx/server/lua_wrapping.h"

#include <cstring>
#include <optional>
#include <unordered_map>

namespace gmx::client
{
	namespace
	{
		namespace wrapping = server::wrapping;
		using lua::lua_State;

		/// Registry key of the table of each object's world position, weak in its objects
		constexpr const char* PlacedKey = "gmx world objects";
		/// The same for audio channels: each one's table of its position and, if it was given one, its direction
		constexpr const char* ChannelsKey = "gmx audio channels";
		constexpr int ChannelPosition = 1;
		constexpr int ChannelDirection = 2;

		/// Pushes the table, made on first use
		void PushPlaced(const lua::Api& api, lua_State* L, const char* key = PlacedKey)
		{
			api.getfield(L, lua::RegistryIndex, key);
			if (api.type(L, -1) == lua::Table)
				return;
			api.settop(L, -2);
			api.createtable(L, 0, 0);
			api.createtable(L, 0, 1);
			api.pushstring(L, "k");
			api.setfield(L, -2, "__mode");
			api.setmetatable(L, -2);
			api.pushvalue(L, -1);
			api.setfield(L, lua::RegistryIndex, key);
		}

		/// ProjectedTexture:SetPos(position): remembered in world space, then placed as usual
		int SetPosWrapper(lua_State* L)
		{
			const auto& api = wrapping::Lua();
			if (auto position = wrapping::VectorArgument(L, 2); position && api.type(L, 1) == lua::Userdata)
			{
				int top = api.gettop(L);
				PushPlaced(api, L);
				api.pushvalue(L, 1);
				api.getfield(L, lua::RegistryIndex, "Vector");
				lua::PushVector(api, L, *position, api.gettop(L));
				api.remove(L, -2);
				api.rawset(L, -3);
				api.settop(L, top);
			}
			return wrapping::CallOriginal(L);
		}

		/// How far the player goes before the projected textures are placed again. One placed from far away can stay
		/// dark once the player is near it, past the map
		constexpr double ReplaceDistance = 1024.0;

		/// A light Lua placed: its world position, and the floats GMX gave the engine for it
		struct Light
		{
			math::Vector3d world;
			math::Vector3f floats;
		};

		// DynamicLight's slots are a fixed array, so their addresses stay
		constexpr std::size_t MaxLights = 1024;
		/// How far into a dlight_t to look for the floats of its origin
		constexpr std::ptrdiff_t LightSearch = 0x40;

		std::unordered_map<std::byte*, Light>& Lights()
		{
			static std::unordered_map<std::byte*, Light> lights;
			return lights;
		}

		/// Where dlight_t keeps its origin, found the first time Lua sets one
		std::optional<std::ptrdiff_t> lightOrigin;

		math::Vector3f& LightFloats(std::byte* light)
		{
			return *reinterpret_cast<math::Vector3f*>(light + *lightOrigin);
		}

		/// dlight_t's __newindex: pos goes in from the frame, and the light is remembered
		int LightNewIndexWrapper(lua_State* L)
		{
			const auto& api = wrapping::Lua();
			auto frame = engine::ClientFrame();
			std::size_t length = 0;
			const char* key = api.type(L, 2) == lua::String ? api.tolstring(L, 2, &length) : nullptr;
			// GMod takes its keys in any case: ACF sets Pos
			bool pos = key && length == 3 && (key[0] | 0x20) == 'p' && (key[1] | 0x20) == 'o' && (key[2] | 0x20) == 's';
			auto world = frame && pos ? wrapping::VectorArgument(L, 3) : std::nullopt;
			auto* light = static_cast<std::byte*>(lua::ValueAt(api, L, 1, lua::TypeDLight));
			if (!world || !light)
				return wrapping::CallOriginal(L);
			auto floats = mirror::Narrow(*world - *frame);
			wrapping::ReplaceVector(L, 3, *world - *frame);
			int results = wrapping::CallOriginal(L);
			// zeros could be any field
			bool zero = floats.x == 0.0f && floats.y == 0.0f && floats.z == 0.0f;
			for (std::ptrdiff_t at = 0; !lightOrigin && !zero && at + 12 <= LightSearch; at += 4)
			{
				math::Vector3f found;
				std::memcpy(&found, light + at, sizeof(found));
				if (mirror::SameBits(found, floats))
					lightOrigin = at;
			}
			if (!lightOrigin)
				return results;
			auto& lights = Lights();
			if (lights.size() >= MaxLights && !lights.contains(light))
				lights.clear();
			lights[light] = {*world, floats};
			return results;
		}

		/// object:method(...) with what's on top as its arguments, errors caught
		bool CallMethodWith(const lua::Api& api, lua_State* L, int object, const char* method, int arguments)
		{
			api.getfield(L, object, method);
			if (api.type(L, -1) != lua::Function)
			{
				api.settop(L, -(arguments + 2));
				return false;
			}
			api.insert(L, -(arguments + 1));
			api.pushvalue(L, object);
			api.insert(L, -(arguments + 1));
			if (api.pcall(L, arguments + 1, 0, 0) != 0)
			{
				api.settop(L, -2);
				return false;
			}
			return true;
		}

		/// Pushes table[index], for a table at an absolute index
		void PushAt(const lua::Api& api, lua_State* L, int table, int index)
		{
			api.pushnumber(L, index);
			api.rawget(L, table);
		}

		/// table[index] = value, as a Vector of the table's own: the one it has is written, else it gets a new one
		void KeepVector(const lua::Api& api, lua_State* L, int table, int index, const math::Vector3d& value)
		{
			PushAt(api, L, table, index);
			auto kept = lua::VectorRef::At(api, L, -1);
			api.settop(L, -2);
			if (kept && kept->HasDoubles())
				return kept->Set(value);
			api.getfield(L, lua::RegistryIndex, "Vector");
			lua::PushVector(api, L, value, api.gettop(L));
			api.remove(L, -2);
			api.rawseti(L, table, index);
		}

		/// IGModAudioChannel:SetPos(position, direction): remembered in world space, then it goes in from the frame.
		/// The direction is one, and stays as it is
		int ChannelSetPosWrapper(lua_State* L)
		{
			const auto& api = wrapping::Lua();
			auto frame = engine::ClientFrame();
			auto position = frame && lua::ValueAt(api, L, 1, lua::TypeSoundHandle) ? wrapping::VectorArgument(L, 2) : std::nullopt;
			if (!position)
				return wrapping::CallOriginal(L);
			auto direction = wrapping::VectorArgument(L, 3);
			int top = api.gettop(L);
			PushPlaced(api, L, ChannelsKey);
			int channels = api.gettop(L);
			api.pushvalue(L, 1);
			api.rawget(L, channels);
			if (api.type(L, -1) != lua::Table)
			{
				api.settop(L, channels);
				api.createtable(L, 2, 0);
				api.pushvalue(L, 1);
				api.pushvalue(L, -2);
				api.rawset(L, channels);
			}
			int kept = api.gettop(L);
			KeepVector(api, L, kept, ChannelPosition, *position);
			if (direction)
				KeepVector(api, L, kept, ChannelDirection, *direction);
			else
			{
				api.pushnil(L);
				api.rawseti(L, kept, ChannelDirection);
			}
			api.settop(L, top);
			wrapping::ReplaceVector(L, 2, *position - *frame);
			return wrapping::CallOriginal(L);
		}

		/// Where Lua placed the channel at index, in world space
		std::optional<math::Vector3d> PlacedChannel(const lua::Api& api, lua_State* L, int index)
		{
			if (!lua::ValueAt(api, L, index, lua::TypeSoundHandle))
				return std::nullopt;
			int top = api.gettop(L);
			std::optional<math::Vector3d> position;
			api.getfield(L, lua::RegistryIndex, ChannelsKey);
			if (api.type(L, -1) == lua::Table)
			{
				api.pushvalue(L, index);
				api.rawget(L, -2);
				if (api.type(L, -1) == lua::Table)
				{
					PushAt(api, L, api.gettop(L), ChannelPosition);
					if (auto kept = lua::VectorRef::At(api, L, -1))
						position = kept->Get();
				}
			}
			api.settop(L, top);
			return position;
		}

		/// IGModAudioChannel:GetPos(): where Lua placed it, while BASS still has what that came to in the frame, else
		/// what BASS has, from the frame
		int ChannelGetPosWrapper(lua_State* L)
		{
			const auto& api = wrapping::Lua();
			auto frame = engine::ClientFrame();
			if (!frame)
				return wrapping::CallOriginal(L);
			auto placed = PlacedChannel(api, L, 1);
			int results = wrapping::CallOriginal(L);
			auto vector = results >= 1 ? lua::VectorRef::At(api, L, 1) : std::nullopt;
			if (!vector)
				return results;
			auto world = vector->Get() + *frame;
			if (placed && mirror::SameBits(mirror::Narrow(*placed - *frame), vector->Floats()))
				world = *placed;
			wrapping::SetResultVector(L, 1, world, {});
			return results;
		}

		/// object:IsValid(), false on an error or without the method
		bool StillValid(const lua::Api& api, lua_State* L, int object)
		{
			int top = api.gettop(L);
			bool valid = false;
			api.getfield(L, object, "IsValid");
			if (api.type(L, -1) == lua::Function)
			{
				api.pushvalue(L, object);
				valid = api.pcall(L, 1, 1, 0) == 0 && api.toboolean(L, -1) != 0;
			}
			api.settop(L, top);
			return valid;
		}

		struct Wrapped
		{
			const char* metaName;
			const char* field;
			lua::CFunction wrapper;
		};

		constexpr Wrapped Wrappers[] = {
			{"ProjectedTexture", "SetPos", &SetPosWrapper},
			{"dlight_t", "__newindex", &LightNewIndexWrapper},
			{"IGModAudioChannel", "SetPos", &ChannelSetPosWrapper},
			{"IGModAudioChannel", "GetPos", &ChannelGetPosWrapper},
		};
	}

	std::expected<void, std::string> InstallWorldObjects(const lua::Api& api, lua_State* L)
	{
		std::string missing;
		for (const auto& wrapped : Wrappers)
		{
			if (auto done = wrapping::Wrap(api, L, wrapped.metaName, wrapped.field, wrapped.wrapper); !done)
				missing += (missing.empty() ? "" : ", ") + done.error();
		}
		if (!missing.empty())
			return std::unexpected(missing);
		return {};
	}

	// the lights still holding what GMX gave them. A slot something else took is forgotten
	void ShiftLights(const math::Vector3d& frame)
	{
		auto& lights = Lights();
		for (auto at = lights.begin(); at != lights.end();)
		{
			auto& floats = LightFloats(at->first);
			if (!mirror::SameBits(floats, at->second.floats))
			{
				at = lights.erase(at);
				continue;
			}
			at->second.floats = mirror::Narrow(at->second.world - frame);
			floats = at->second.floats;
			++at;
		}
	}

	void PlaceProjectedTextures(lua_State* L, const math::Vector3d& frame, const math::Vector3d& player)
	{
		static std::optional<math::Vector3d> placedFrame;
		static math::Vector3d placedFrom;
		bool moved = placedFrame && (placedFrame->x != 0.0 || placedFrame->y != 0.0 || placedFrame->z != 0.0) &&
			math::Length(player - placedFrom) > ReplaceDistance;
		if (placedFrame == frame && !moved)
			return;
		placedFrame = frame;
		placedFrom = player;
		const auto* api = lua::LoadedApi();
		if (!api || !L)
			return;
		int top = api->gettop(L);
		PushPlaced(*api, L);
		int placed = api->gettop(L);
		api->pushnil(L);
		while (api->next(L, placed))
		{
			int object = api->gettop(L) - 1;
			int value = api->gettop(L);
			if (api->type(L, object) == lua::Userdata)
			{
				api->pushvalue(L, value);
				if (CallMethodWith(*api, L, object, "SetPos", 1))
					CallMethodWith(*api, L, object, "Update", 0);
			}
			api->settop(L, object);
		}
		api->settop(L, top);
	}

	void PlaceAudioChannels(lua_State* L)
	{
		const auto* api = lua::LoadedApi();
		if (!api || !L)
			return;
		int top = api->gettop(L);
		api->getfield(L, lua::RegistryIndex, ChannelsKey);
		int channels = api->gettop(L);
		if (api->type(L, channels) != lua::Table)
			return api->settop(L, top);
		api->pushnil(L);
		while (api->next(L, channels))
		{
			int channel = api->gettop(L) - 1;
			int kept = api->gettop(L);
			if (api->type(L, channel) == lua::Userdata && api->type(L, kept) == lua::Table)
			{
				if (StillValid(*api, L, channel))
				{
					// SetPos is the wrapper by now: it takes the world position and the frame as it is
					PushAt(*api, L, kept, ChannelPosition);
					PushAt(*api, L, kept, ChannelDirection);
					int arguments = 2;
					if (api->type(L, -1) == lua::Nil)
					{
						api->settop(L, -2);
						arguments = 1;
					}
					CallMethodWith(*api, L, channel, "SetPos", arguments);
				}
				else
				{
					// stopped. A field can be cleared while the table is gone through
					api->pushvalue(L, channel);
					api->pushnil(L);
					api->rawset(L, channels);
				}
			}
			api->settop(L, channel);
		}
		api->settop(L, top);
	}
}
