#include "gmx/server/lua_json.h"

#include "gmx/lua/userdata.h"
#include "gmx/mirror/mirror.h"
#include "gmx/server/lua_wrapping.h"
#include "gmx/vphysics/constraint_frames.h"

#include <array>
#include <charconv>
#include <unordered_set>

namespace gmx::server
{
	namespace
	{
		using lua::lua_State;
		using namespace wrapping;

		constexpr std::string_view Mark = "@gmx";

		/// Past the stock world, and not exactly its floats
		bool NeedsDouble(const math::Vector3d& value)
		{
			return vphysics::IsFar(value) && math::Vector3d(mirror::Narrow(value)) != value;
		}

		/// "[x y z]" and nothing else
		std::optional<math::Vector3d> ReadVector(std::string_view text)
		{
			if (text.size() < 7 || text.front() != '[' || text.back() != ']')
				return std::nullopt;
			const char* at = text.data() + 1;
			const char* end = text.data() + text.size() - 1;
			std::array<double, 3> values{};
			for (double& value : values)
			{
				while (at != end && *at == ' ')
					++at;
				auto read = std::from_chars(at, end, value);
				if (read.ec != std::errc{})
					return std::nullopt;
				at = read.ptr;
			}
			while (at != end && *at == ' ')
				++at;
			if (at != end)
				return std::nullopt;
			return math::Vector3d{values[0], values[1], values[2]};
		}

		void PushTable(lua_State* L)
		{
			Lua().createtable(L, 0, 0);
		}

		/// Calls visit(table, key, value) with the stack indices of every field of the table at index, and of the tables
		/// in it
		template <class Visit>
		void ForEachField(lua_State* L, int index, Visit visit)
		{
			const auto& api = Lua();
			int top = api.gettop(L);
			PushTable(L);
			int queue = api.gettop(L);
			api.pushvalue(L, index);
			api.rawseti(L, queue, 1);
			std::unordered_set<const void*> seen{api.topointer(L, index)};
			int count = 1;
			for (int i = 1; i <= count; ++i)
			{
				api.pushnumber(L, i);
				api.rawget(L, queue);
				int table = api.gettop(L);
				api.pushnil(L);
				while (api.next(L, table))
				{
					int value = api.gettop(L);
					if (api.type(L, value) == lua::Table)
					{
						if (seen.insert(api.topointer(L, value)).second)
						{
							api.pushvalue(L, value);
							api.rawseti(L, queue, ++count);
						}
					}
					else
						visit(table, value - 1, value);
					api.settop(L, value - 1);
				}
				api.settop(L, queue);
			}
			api.settop(L, top);
		}

		/// The far vectors are strings while the game writes the table, and put back after
		int TableToJson(lua_State* L)
		{
			const auto& api = Lua();
			if (api.type(L, 1) != lua::Table)
				return CallOriginal(L);

			// below the arguments, where the call leaves it alone
			PushTable(L);
			api.insert(L, 1);
			int changed = 0;
			ForEachField(L, 2, [&](int table, int key, int value) {
				auto vector = lua::VectorRef::At(api, L, value);
				if (!vector || !NeedsDouble(vector->Get()))
					return;
				for (int part : {table, key, value})
				{
					api.pushvalue(L, part);
					api.rawseti(L, 1, ++changed);
				}
				auto text = JsonVector(vector->Get());
				api.pushvalue(L, key);
				api.pushlstring(L, text.data(), text.size());
				api.rawset(L, table);
			});

			int arguments = api.gettop(L) - 1;
			api.pushvalue(L, Original);
			api.insert(L, 2);
			bool ok = api.pcall(L, arguments, lua::MultipleReturns, 0) == 0;
			int results = api.gettop(L) - 1;
			for (int i = 1; i < changed; i += 3)
			{
				for (int part = 0; part < 3; ++part)
				{
					api.pushnumber(L, i + part);
					api.rawget(L, 1);
				}
				api.rawset(L, -3);
				api.settop(L, results + 1);
			}
			if (!ok)
				return api.error(L);
			return results;
		}

		int JsonToTable(lua_State* L)
		{
			const auto& api = Lua();
			std::size_t length = 0;
			const char* text = api.type(L, 1) == lua::String ? api.tolstring(L, 1, &length) : nullptr;
			// ignoreConversions: vectors stay strings
			if (!text || api.toboolean(L, 3))
				return CallOriginal(L);
			{
				auto marked = MarkJsonVectors({text, length});
				if (!marked)
					return CallOriginal(L);
				api.pushlstring(L, marked->data(), marked->size());
			}
			api.insert(L, 1);
			api.remove(L, 2);
			int results = CallOriginal(L);
			if (results < 1 || api.type(L, 1) != lua::Table)
				return results;
			ForEachField(L, 1, [&](int table, int key, int value) {
				if (api.type(L, value) != lua::String)
					return;
				std::size_t size = 0;
				const char* at = api.tolstring(L, value, &size);
				auto vector = MarkedJsonVector({at, size});
				if (!vector)
					return;
				api.pushvalue(L, key);
				lua::PushVector(api, L, *vector, VectorMetatable);
				api.rawset(L, table);
			});
			return results;
		}
	}

	std::string JsonVector(const math::Vector3d& value)
	{
		std::string text = "[";
		for (double axis : {value.x, value.y, value.z})
		{
			std::array<char, 400> digits;
			auto written = std::to_chars(digits.data(), digits.data() + digits.size(), axis, std::chars_format::fixed);
			if (text.size() > 1)
				text += ' ';
			text.append(digits.data(), written.ptr);
		}
		return text + ']';
	}

	std::optional<std::string> MarkJsonVectors(std::string_view json)
	{
		std::string marked;
		std::size_t copied = 0;
		for (auto at = json.find("\"["); at != std::string_view::npos; at = json.find("\"[", at + 2))
		{
			auto close = json.find('"', at + 1);
			if (close == std::string_view::npos)
				break;
			auto vector = ReadVector(json.substr(at + 1, close - at - 1));
			if (!vector || !NeedsDouble(*vector))
				continue;
			// a key stays as it is
			auto after = json.find_first_not_of(" \t\r\n", close + 1);
			if (after != std::string_view::npos && json[after] == ':')
				continue;
			marked.append(json.substr(copied, at + 1 - copied)).append(Mark);
			copied = at + 1;
		}
		if (copied == 0)
			return std::nullopt;
		return marked.append(json.substr(copied));
	}

	std::optional<math::Vector3d> MarkedJsonVector(std::string_view text)
	{
		if (!text.starts_with(Mark))
			return std::nullopt;
		return ReadVector(text.substr(Mark.size()));
	}

	std::expected<void, std::string> InstallJsonFunctions(const lua::Api& api, lua_State* L)
	{
		if (auto wrapped = WrapLibrary(api, L, "util", "TableToJSON", TableToJson); !wrapped)
			return wrapped;
		return WrapLibrary(api, L, "util", "JSONToTable", JsonToTable);
	}
}
