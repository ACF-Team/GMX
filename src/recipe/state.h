#pragma once

#include "recipe/kit.h"

#include <memory>
#include <string>
#include <vector>

struct lua_State;

// Recipes' Lua: a LuaJIT of GMX's own, apart from the game's. A script gets lists and steps, never ffi, files or a way out
// (lua/core.lua)

namespace gmx::recipe
{
	/// One file of a recipe. They run in order and see each other's globals
	struct Script
	{
		std::string name, text;
	};

	struct Limits
	{
		/// Lists and shapes, and Lua's own memory
		std::int64_t stepBytes = std::int64_t{8} << 30;
		std::size_t luaBytes = std::size_t{1} << 30;
		double seconds = 1800.0;
		/// Off for the same without LuaJIT's compiler
		bool compile = true;
		/// Trusted Lua that runs before the scripts with what they get and what's under it, for tests
		std::string extend;
	};

	/// A recipe's scripts, ready to run on a kit. One thread at a time
	class State
	{
	public:
		/// side: lua/'s file for the kit's half of a recipe, with what it calls. What it returns is what Call calls. Null with why
		static std::unique_ptr<State> Make(Kit& kit, const char* side, std::size_t sideSize, void* const* sideCalls, const std::vector<Script>& scripts,
			const Limits& limits, std::string& error);
		~State();
		State(const State&) = delete;
		State& operator=(const State&) = delete;

		/// push puts its arguments on Lua's stack and says how many. False with why: the state's of no more use then
		template <class Push>
		bool Call(Push&& push, double seconds, std::string& error)
		{
			Begin();
			return End(push(lua_), seconds, error);
		}

	private:
		struct Memory
		{
			std::size_t held = 0, most = 0;
		};

		State(Kit& kit, std::size_t bytes) : kit_(kit), memory_{0, bytes} {}
		static void* Allocate(void* memory, void* block, std::size_t was, std::size_t is);
		void Begin();
		bool End(int arguments, double seconds, std::string& error);
		std::string Error() const;

		Kit& kit_;
		Memory memory_;
		lua_State* lua_ = nullptr;
		int entry_ = 0;
	};
}
