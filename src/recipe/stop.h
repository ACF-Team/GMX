#pragma once

extern "C"
{
#include "lua.h"
}

#if defined(_WIN32)
#include <cstdint>
#else
#include <pthread.h>
#endif

// Stopping LuaJIT from another thread. It keeps its hooks in one byte with whether it's in one, and in a finalizer it counts as in one.
// lua_sethook reads that byte and writes it back: done while the other thread changes it, LuaJIT is in a hook for good, and nothing
// stops or compiles it any more. So the other thread is held still meanwhile, as it is in a signal handler, which lua_sethook is made
// for

namespace gmx::recipe
{
#if defined(_WIN32)
	using RunningThread = std::uint32_t;
#else
	using RunningThread = pthread_t;
#endif
	RunningThread ThisThread();

	/// Has hook called at the next thing state does, which runs on thread. From one thread at a time. False when now isn't the moment.
	/// It can be lost even so, where LuaJIT was just changing its hooks: ask again for as long as it runs
	bool StopLua(RunningThread thread, lua_State* state, lua_Hook hook);

	/// Whether state is in a hook or what counts as one
	bool InHook(lua_State* state);
}
