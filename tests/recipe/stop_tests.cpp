#include "recipe/stop.h"

extern "C"
{
#include "lauxlib.h"
#include "lua.h"
#include "lualib.h"
}

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <string>
#include <thread>
#include <vector>

using namespace gmx;

namespace
{
	std::vector<bool> seen;

	int See(lua_State* state)
	{
		seen.push_back(recipe::InHook(state));
		return 0;
	}

	void SeeHook(lua_State* state, lua_Debug*)
	{
		See(state);
	}

	void Enough(lua_State* state, lua_Debug*)
	{
		luaL_error(state, "enough");
	}

	struct Lua
	{
		Lua() : state(luaL_newstate())
		{
			luaL_openlibs(state);
			lua_register(state, "See", See);
		}
		~Lua() { lua_close(state); }
		std::string Run(const char* text) { return luaL_dostring(state, text) ? lua_tostring(state, -1) : ""; }

		lua_State* state;
	};
}

TEST(RecipeStop, KnowsWhenLuaIsInAHook)
{
	Lua lua;
	seen.clear();
	EXPECT_EQ(lua.Run("See()"), "");
	EXPECT_EQ(seen, std::vector<bool>{false});
	// a finalizer counts as one
	seen.clear();
	EXPECT_EQ(lua.Run("local p = newproxy(true) getmetatable(p).__gc = function() See() end p = nil collectgarbage() collectgarbage() See()"), "");
	EXPECT_EQ(seen, (std::vector<bool>{true, false}));
	seen.clear();
	lua_sethook(lua.state, SeeHook, LUA_MASKCALL, 0);
	EXPECT_EQ(lua.Run("See()"), "");
	lua_sethook(lua.state, nullptr, 0, 0);
	ASSERT_GE(seen.size(), 2u);
	EXPECT_TRUE(seen.front());
	EXPECT_FALSE(seen.back());
	EXPECT_FALSE(recipe::InHook(lua.state));
}

class RecipeStopAlways : public testing::TestWithParam<const char*>
{
};

TEST_P(RecipeStopAlways, FromAnotherThread)
{
	for (int run = 0; run < 60; ++run)
	{
		Lua lua;
		std::atomic<bool> over = false;
		std::string error;
		std::atomic<recipe::RunningThread> thread{};
		std::atomic<bool> started = false;
		std::thread runs([&] {
			thread = recipe::ThisThread();
			started = true;
			error = lua.Run(GetParam());
			over = true;
		});
		while (!started)
			std::this_thread::yield();
		// anywhere from its start to when it's all compiled
		std::this_thread::sleep_for(std::chrono::microseconds(run * 150));
		const auto start = std::chrono::steady_clock::now();
		while (!over && std::chrono::steady_clock::now() - start < std::chrono::seconds(20))
		{
			recipe::StopLua(thread, lua.state, Enough);
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		ASSERT_TRUE(over);
		runs.join();
		EXPECT_NE(error.find("enough"), std::string::npos) << error;
	}
}

INSTANTIATE_TEST_SUITE_P(All, RecipeStopAlways, testing::Values("while true do end", "local n = 0 while true do n = n + 1 end",
													 "while true do local t = {} for i = 1, 20 do t[i] = {i} end end",
													 "local function gc() end while true do local p = newproxy(true) getmetatable(p).__gc = gc end",
													 "local ffi = require 'ffi' while true do ffi.gc(ffi.new 'int[4]', function() end) end",
													 "while true do local c = coroutine.wrap(function() for i = 1, 9 do coroutine.yield(i) end end) for i = 1, 9 do c() end end",
													 "local s = '' while true do s = (s .. 'a'):sub(-50):gsub('a', 'b') end",
													 "local k = 0 while true do k = k + 1 local f = loadstring('local a = 0 for i = 1, 200 do a = a + i * ' .. k .. ' end return a') f() end"));
