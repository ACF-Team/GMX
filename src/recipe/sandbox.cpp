#include "recipe/sandbox.h"

#include "recipe/embedded.h"
#include "recipe/steps.h"

extern "C"
{
#include "lauxlib.h"
#include "lua.h"
#include "lualib.h"
}

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <stdexcept>
#include <thread>

namespace gmx::recipe
{
	namespace
	{
		struct LuaMemory
		{
			std::size_t held = 0, most = 0;
		};

		void* Allocate(void* memory, void* block, std::size_t was, std::size_t is)
		{
			auto& m = *static_cast<LuaMemory*>(memory);
			if (!block)
				was = 0;
			if (is == 0)
			{
				m.held -= was;
				std::free(block);
				return nullptr;
			}
			if (is > was && m.held + is - was > m.most)
				return nullptr;
			void* made = std::realloc(block, is);
			if (made)
				m.held = m.held + is - was;
			return made;
		}

		void TooLong(lua_State* state, lua_Debug*)
		{
			luaL_error(state, "took too long");
		}

		// What host.lua calls through ffi. No C++ exception may leave them
		extern "C"
		{
			std::uint32_t RecipeDo(Run* run, int step, const double* numbers, List* const* lists)
			{
				try
				{
					return run->Do(step, numbers, lists);
				}
				catch (const std::exception& e)
				{
					run->error = e.what();
					return Run::Failed;
				}
			}

			List* RecipeList(Run* run, std::uint32_t stride)
			{
				try
				{
					run->LetGo();
					return run->lists.Make(stride);
				}
				catch (const std::exception&)
				{
					return nullptr;
				}
			}

			int RecipeNeed(Run* run, List* list, std::uint32_t count)
			{
				try
				{
					return run->lists.Need(*list, count) ? 1 : 0;
				}
				catch (const std::exception&)
				{
					return 0;
				}
			}

			void RecipeRow(const Run* run, std::uint32_t index, double distance, double* out)
			{
				if (index >= run->roads.Count())
					return;
				const Road& road = run->roads[index];
				const auto row = road.At(distance);
				const DVector deck = Road::DeckPoint(road, row, 0.0);
				for (const DVector& v : {deck, row.right, row.up, row.tangent})
				{
					*out++ = v.x;
					*out++ = v.y;
					*out++ = v.z;
				}
				*out = row.flRadius;
			}

			int RecipeSweep(Run* run)
			{
				return run->budget.Sweep() ? 1 : 0;
			}

			// what doesn't fit in the note of it stays until the run ends
			void RecipeDropShape(Run* run, void* shape)
			{
				try
				{
					run->Drop(static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(shape) - 1));
				}
				catch (const std::exception&)
				{
				}
			}

			void RecipeDropList(Run* run, void* list)
			{
				try
				{
					run->Drop(static_cast<List*>(list));
				}
				catch (const std::exception&)
				{
				}
			}

			const char* RecipeError(const Run* run)
			{
				return run->error.c_str();
			}
		}

		/// Stops a run when its time's up
		class Watch
		{
		public:
			Watch(lua_State* state, Budget& budget, double seconds)
				: thread_([this, state, &budget, seconds] {
					std::unique_lock lock(mutex_);
					if (done_.wait_for(lock, std::chrono::duration<double>(seconds), [this] { return isDone_; }))
						return;
					budget.Stop();
					// the one thing Lua lets another thread do. LuaJIT looks at it in compiled loops too (LUAJIT_ENABLE_CHECKHOOK)
					lua_sethook(state, TooLong, LUA_MASKCOUNT | LUA_MASKLINE | LUA_MASKCALL, 1);
				})
			{
			}

			~Watch()
			{
				{
					std::lock_guard lock(mutex_);
					isDone_ = true;
				}
				done_.notify_one();
				thread_.join();
			}

		private:
			std::mutex mutex_;
			std::condition_variable done_;
			bool isDone_ = false;
			std::thread thread_;
		};

		std::string ErrorOf(lua_State* state)
		{
			const char* text = lua_tostring(state, -1);
			return text ? text : "an error that's no text";
		}
	}

	bool Decide(const std::vector<curvegeometry::JoinCurve>& curves, const std::vector<Script>& scripts, const std::vector<std::string>& functions,
		const Limits& limits, std::vector<curvegeometry::CurveJoins>& out, std::string& error, const Square* only, unsigned threads)
	{
		Run run(curves, limits.stepBytes, only, threads);
		List* roads = run.lists.Make(9);
		for (std::size_t r = 0; r < run.roads.Count(); ++r)
		{
			double* record = roads ? run.lists.Add(*roads) : nullptr;
			if (!record)
			{
				error = "out of memory";
				return false;
			}
			const Road& road = run.roads[r];
			const double values[] = {road.deck0, road.deck1, road.deckY, road.wide[0], road.wide[1], road.high, road.down, road.From(), road.To()};
			std::copy(std::begin(values), std::end(values), record);
		}

		LuaMemory memory{0, limits.luaBytes};
		std::unique_ptr<lua_State, decltype(&lua_close)> state(lua_newstate(Allocate, &memory), lua_close);
		if (!state)
		{
			error = "no memory for Lua";
			return false;
		}
		lua_State* L = state.get();
		luaL_openlibs(L);
		bool ok = luaL_loadbuffer(L, embedded::host, embedded::hostSize, "=host") == 0;
		if (ok)
		{
			void* calls[] = {&run, reinterpret_cast<void*>(&RecipeDo), reinterpret_cast<void*>(&RecipeList), reinterpret_cast<void*>(&RecipeNeed),
				reinterpret_cast<void*>(&RecipeRow), reinterpret_cast<void*>(&RecipeError), roads, reinterpret_cast<void*>(&RecipeDropShape),
				reinterpret_cast<void*>(&RecipeDropList), reinterpret_cast<void*>(&RecipeSweep)};
			lua_pushlightuserdata(L, calls);
			lua_pushboolean(L, limits.compile);
			lua_pushlstring(L, limits.extend.data(), limits.extend.size());
			lua_createtable(L, static_cast<int>(scripts.size()), 0);
			for (std::size_t i = 0; i < scripts.size(); ++i)
			{
				lua_createtable(L, 2, 0);
				lua_pushlstring(L, scripts[i].name.data(), scripts[i].name.size());
				lua_rawseti(L, -2, 1);
				lua_pushlstring(L, scripts[i].text.data(), scripts[i].text.size());
				lua_rawseti(L, -2, 2);
				lua_rawseti(L, -2, static_cast<int>(i) + 1);
			}
			lua_createtable(L, static_cast<int>(functions.size()), 0);
			for (std::size_t i = 0; i < functions.size(); ++i)
			{
				lua_pushlstring(L, functions[i].data(), functions[i].size());
				lua_rawseti(L, -2, static_cast<int>(i) + 1);
			}
			Watch watch(L, run.budget, limits.seconds);
			ok = lua_pcall(L, 5, 0, 0) == 0;
		}
		if (!ok)
			error = ErrorOf(L);
		else if (run.budget.Stopped())
		{
			// half of a step's work is none
			error = run.budget.Why();
			ok = false;
		}
		if (!ok)
			return false;
		out = run.Finish();
		return true;
	}

	const std::vector<Script>& JunctionScripts()
	{
		static const std::vector<Script> scripts = {
			{"junctions", std::string(embedded::junctions, embedded::junctionsSize)},
			{"merges", std::string(embedded::merges, embedded::mergesSize)},
			{"crossings", std::string(embedded::crossings, embedded::crossingsSize)},
		};
		return scripts;
	}

	const std::vector<std::string>& JunctionFunctions()
	{
		static const std::vector<std::string> functions = {"Cross", "Make", "Merge"};
		return functions;
	}

	std::vector<curvegeometry::CurveJoins> Junctions(const std::vector<curvegeometry::JoinCurve>& curves)
	{
		std::vector<curvegeometry::CurveJoins> joins;
		std::string error;
		if (!curves.empty() && !DecideInSquares(curves, JunctionScripts(), JunctionFunctions(), Limits(), joins, error))
			throw std::runtime_error("junctions: " + error);
		return joins;
	}

	std::vector<curvegeometry::CurveJoins> JunctionsOnThisThread(const std::vector<curvegeometry::JoinCurve>& curves)
	{
		std::vector<curvegeometry::CurveJoins> joins;
		std::string error;
		if (!curves.empty() && !Decide(curves, JunctionScripts(), JunctionFunctions(), Limits(), joins, error, nullptr, 1))
			throw std::runtime_error("junctions: " + error);
		return joins;
	}
}
