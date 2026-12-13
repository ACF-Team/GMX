#pragma once

#include "gmx/lua/lua_api.h"
#include "gmx/math/vector.h"

#include <array>
#include <expected>
#include <optional>
#include <string>

// Wrapping the game's Lua C functions: each wrapper closes over the stock function and the Vector metatable

namespace gmx::server::wrapping
{
	inline constexpr int Original = lua::UpvalueIndex(1);
	inline constexpr int VectorMetatable = lua::UpvalueIndex(2);
	/// What WrapWith was given
	inline constexpr int Data = lua::UpvalueIndex(3);

	const lua::Api& Lua();

	/// The stock function with this call's arguments. Its results replace them
	int CallOriginal(lua::lua_State* L);
	/// The same, in whatever query frame this thread is in. A Lua error comes back as false, its message on top
	bool CallOriginalInFrame(lua::lua_State* L, int& results);

	std::optional<math::Vector3d> VectorArgument(lua::lua_State* L, int index);

	/// Replaces the argument at index
	void ReplaceVector(lua::lua_State* L, int index, const math::Vector3d& value);

	/// A call's Vector arguments, by userdata, taken before the call
	struct ArgumentVectors
	{
		std::array<const void*, 8> userdata{};
		int count = 0;

		bool Has(const void* vector) const;
	};
	ArgumentVectors VectorArguments(lua::lua_State* L);

	/// Sets the result at index to value. A Vector a C function made is written in place when it has room for the doubles:
	/// no second one for the garbage collector. One of the arguments, a stock-sized one or a Lua function's is replaced
	void SetResultVector(lua::lua_State* L, int index, const math::Vector3d& value, const ArgumentVectors& arguments);

	/// self:method() with self at index 1, its results left on the stack. False if there's no such method
	bool CallMethod(lua::lua_State* L, const char* method, int results);
	/// The same with self at any absolute index
	bool CallMethodOn(lua::lua_State* L, int self, const char* method, int results);
	bool MethodIsTrue(lua::lua_State* L, const char* method);

	/// table[field] as a Vector, for a table at index
	std::optional<math::Vector3d> VectorField(lua::lua_State* L, int table, const char* field);

	/// metaName.field, and the same function wherever else the registry's tables hold it
	std::expected<void, std::string> Wrap(const lua::Api& api, lua::lua_State* L, const char* metaName, const char* field,
		lua::CFunction wrapper);
	/// Wrap with a third upvalue, data, for the wrapper
	std::expected<void, std::string> WrapWith(const lua::Api& api, lua::lua_State* L, const char* metaName, const char* field,
		lua::CFunction wrapper, const void* data);
	std::expected<void, std::string> WrapLibraryWith(const lua::Api& api, lua::lua_State* L, const char* library, const char* field,
		lua::CFunction wrapper, const void* data);
	std::expected<void, std::string> WrapGlobal(const lua::Api& api, lua::lua_State* L, const char* name, lua::CFunction wrapper);
	std::expected<void, std::string> WrapGlobalWith(const lua::Api& api, lua::lua_State* L, const char* name, lua::CFunction wrapper,
		const void* data);
	/// library.field, as in util.TraceLine
	std::expected<void, std::string> WrapLibrary(const lua::Api& api, lua::lua_State* L, const char* library, const char* field,
		lua::CFunction wrapper);
}
