#include "recipe/state.h"

#include "recipe/embedded.h"
#include "recipe/stop.h"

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
#include <mutex>
#include <thread>

namespace gmx::recipe
{
	namespace
	{
		using Clock = std::chrono::steady_clock;

		void TooLong(lua_State* state, lua_Debug*)
		{
			luaL_error(state, "took too long");
		}

		/// Stops runs when their time's up: one thread for them all, there while something runs and a little after
		class Watchdog
		{
		public:
			/// Never destroyed: its thread can be the last to use it
			static Watchdog& Get()
			{
				static Watchdog* const watchdog = new Watchdog;
				return *watchdog;
			}

			/// On the thread that's going to run it
			void Add(lua_State* state, Budget& budget, double seconds)
			{
				const auto until = Clock::now() + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(seconds));
				std::lock_guard lock(mutex_);
				runs_.push_back({state, &budget, until, ThisThread()});
				if (!awake_)
				{
					std::thread([this] { Watch(); }).detach();
					awake_ = true;
				}
				else if (until < next_)
					sooner_.notify_one();
			}

			/// After this the state isn't touched
			void Remove(lua_State* state)
			{
				std::lock_guard lock(mutex_);
				std::erase_if(runs_, [state](const Run& run) { return run.state == state; });
				lua_sethook(state, nullptr, 0, 0);
			}

		private:
			struct Run
			{
				lua_State* state;
				Budget* budget;
				Clock::time_point until;
				RunningThread thread;
			};

			void Watch()
			{
				constexpr auto Idle = std::chrono::seconds(2);
				constexpr auto Soon = std::chrono::milliseconds(1), Again = std::chrono::milliseconds(20);
				std::unique_lock lock(mutex_);
				for (;;)
				{
					const auto now = Clock::now();
					next_ = now + Idle;
					for (Run& run : runs_)
					{
						if (run.until <= now)
						{
							run.budget->Stop();
							// LuaJIT looks at it in compiled loops too (LUAJIT_ENABLE_CHECKHOOK)
							const bool told = StopLua(run.thread, run.state, TooLong);
							run.until = now + (told ? Again : Soon);
						}
						next_ = std::min(next_, run.until);
					}
					const bool idle = runs_.empty();
					sooner_.wait_until(lock, next_);
					if (idle && runs_.empty())
					{
						awake_ = false;
						return;
					}
				}
			}

			std::mutex mutex_;
			std::condition_variable sooner_;
			std::vector<Run> runs_;
			Clock::time_point next_{};
			bool awake_ = false;
		};

		// What core.lua calls through ffi. No C++ exception may leave them
		extern "C"
		{
			std::uint32_t RecipeDo(Kit* kit, int step, const double* numbers, List* const* lists)
			{
				try
				{
					return kit->Do(step, numbers, lists);
				}
				catch (const std::exception& e)
				{
					kit->error = e.what();
					return Kit::Failed;
				}
			}

			List* RecipeList(Kit* kit, std::uint32_t stride)
			{
				try
				{
					kit->LetGo();
					return kit->lists.Make(stride);
				}
				catch (const std::exception&)
				{
					return nullptr;
				}
			}

			int RecipeNeed(Kit* kit, List* list, std::uint32_t count)
			{
				try
				{
					return kit->lists.Need(*list, count) ? 1 : 0;
				}
				catch (const std::exception&)
				{
					return 0;
				}
			}

			int RecipeSort(Kit* kit, List* list, const double* fields)
			{
				try
				{
					return kit->Sort(*list, fields) == Kit::Failed ? 0 : 1;
				}
				catch (const std::exception& e)
				{
					kit->error = e.what();
					return 0;
				}
			}

			int RecipeSweep(Kit* kit)
			{
				return kit->budget.Sweep() ? 1 : 0;
			}

			// what doesn't fit in the note of it stays until the kit goes
			void RecipeDropShape(Kit* kit, void* shape)
			{
				try
				{
					kit->DropShape(static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(shape) - 1));
				}
				catch (const std::exception&)
				{
				}
			}

			void RecipeDropList(Kit* kit, void* list)
			{
				try
				{
					kit->Drop(static_cast<List*>(list));
				}
				catch (const std::exception&)
				{
				}
			}

			const char* RecipeError(const Kit* kit)
			{
				return kit->error.c_str();
			}
		}
	}

	void* State::Allocate(void* memory, void* block, std::size_t was, std::size_t is)
	{
		auto& m = *static_cast<Memory*>(memory);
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

	std::unique_ptr<State> State::Make(Kit& kit, const char* side, std::size_t sideSize, void* const* sideCalls, const std::vector<Script>& scripts,
		const Limits& limits, std::string& error)
	{
		std::unique_ptr<State> state(new State(kit, limits.luaBytes));
		lua_State* L = state->lua_ = lua_newstate(Allocate, &state->memory_);
		if (!L)
		{
			error = "no memory for Lua";
			return nullptr;
		}
		luaL_openlibs(L);
		if (luaL_loadbuffer(L, embedded::core, embedded::coreSize, "=core"))
		{
			error = state->Error();
			return nullptr;
		}
		void* calls[] = {&kit, reinterpret_cast<void*>(&RecipeDo), reinterpret_cast<void*>(&RecipeList), reinterpret_cast<void*>(&RecipeNeed),
			reinterpret_cast<void*>(&RecipeSort), reinterpret_cast<void*>(&RecipeError), reinterpret_cast<void*>(&RecipeDropList),
			reinterpret_cast<void*>(&RecipeDropShape), reinterpret_cast<void*>(&RecipeSweep)};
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
		lua_pushlstring(L, side, sideSize);
		lua_pushlightuserdata(L, const_cast<void**>(sideCalls));
		if (lua_pcall(L, 6, 1, 0))
		{
			error = state->Error();
			return nullptr;
		}
		state->entry_ = luaL_ref(L, LUA_REGISTRYINDEX);
		return state;
	}

	State::~State()
	{
		if (lua_)
			lua_close(lua_);
	}

	void State::Begin()
	{
		lua_rawgeti(lua_, LUA_REGISTRYINDEX, entry_);
	}

	bool State::End(int arguments, double seconds, std::string& error)
	{
		Watchdog::Get().Add(lua_, kit_.budget, seconds);
		bool ok = lua_pcall(lua_, arguments, 0, 0) == 0;
		Watchdog::Get().Remove(lua_);
		if (!ok)
		{
			error = Error();
			lua_settop(lua_, 0);
		}
		else if (kit_.budget.Stopped())
		{
			// half of a step's work is none
			error = kit_.budget.Why();
			ok = false;
		}
		return ok;
	}

	std::string State::Error() const
	{
		const char* text = lua_tostring(lua_, -1);
		return text ? text : "an error that's no text";
	}
}
