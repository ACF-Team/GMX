#include "recipe/stop.h"

#if defined(_WIN32)
#include <windows.h>
#else
#include <atomic>
#include <cerrno>
#include <csignal>
#include <ctime>
#include <mutex>
#endif

extern "C" int GmxRecipeInHook(lua_State* state);

namespace gmx::recipe
{
	namespace
	{
		/// While the thread state runs on is held. No locks and no memory in here: it can have the heap's
		bool Hook(lua_State* state, lua_Hook hook)
		{
			if (GmxRecipeInHook(state))
				return false;
			// off and on again: one that LuaJIT was half through with isn't written anew where it looks as if it was there
			lua_sethook(state, nullptr, 0, 0);
			lua_sethook(state, hook, LUA_MASKCOUNT | LUA_MASKLINE | LUA_MASKCALL, 1);
			return true;
		}

#if !defined(_WIN32)
		/// What the signal is for. It's never let go, so a late signal finds nothing to do instead of something old
		struct Request
		{
			pthread_t thread{};
			lua_State* state = nullptr;
			lua_Hook hook = nullptr;
			std::atomic<bool> open{false};
			std::atomic<bool> done{false};
			bool hooked = false;
		} request;

		/// Hardly anything uses it, and without a handler it does nothing
		constexpr int StopSignal = SIGURG;
		struct sigaction before;

		void OnSignal(int number, siginfo_t* info, void* context)
		{
			const int error = errno;
			if (request.open.load(std::memory_order_acquire) && pthread_equal(request.thread, pthread_self()) &&
				request.open.exchange(false, std::memory_order_acq_rel))
			{
				request.hooked = Hook(request.state, request.hook);
				request.done.store(true, std::memory_order_release);
			}
			else if (before.sa_flags & SA_SIGINFO)
			{
				if (before.sa_sigaction)
					before.sa_sigaction(number, info, context);
			}
			else if (before.sa_handler != SIG_DFL && before.sa_handler != SIG_IGN)
				before.sa_handler(number);
			errno = error;
		}

		void Sleep(long microseconds)
		{
			const timespec time{0, microseconds * 1000};
			nanosleep(&time, nullptr);
		}
#endif
	}

	bool InHook(lua_State* state)
	{
		return GmxRecipeInHook(state) != 0;
	}

#if defined(_WIN32)
	RunningThread ThisThread()
	{
		return GetCurrentThreadId();
	}

	bool StopLua(RunningThread thread, lua_State* state, lua_Hook hook)
	{
		const HANDLE held = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT, FALSE, thread);
		if (!held)
			return false;
		bool hooked = false;
		if (SuspendThread(held) != static_cast<DWORD>(-1))
		{
			// it's only on its way to being held until its registers can be read
			CONTEXT context;
			context.ContextFlags = CONTEXT_CONTROL;
			hooked = GetThreadContext(held, &context) && Hook(state, hook);
			ResumeThread(held);
		}
		CloseHandle(held);
		return hooked;
	}
#else
	RunningThread ThisThread()
	{
		return pthread_self();
	}

	bool StopLua(RunningThread thread, lua_State* state, lua_Hook hook)
	{
		static std::once_flag once;
		std::call_once(once, [] {
			struct sigaction action{};
			action.sa_sigaction = &OnSignal;
			action.sa_flags = SA_SIGINFO | SA_RESTART;
			sigemptyset(&action.sa_mask);
			sigaction(StopSignal, &action, &before);
		});
		request.thread = thread;
		request.state = state;
		request.hook = hook;
		request.hooked = false;
		request.done.store(false, std::memory_order_relaxed);
		request.open.store(true, std::memory_order_release);
		if (pthread_kill(thread, StopSignal) == 0)
		{
			for (int i = 0; i < 1000 && !request.done.load(std::memory_order_acquire); ++i)
				Sleep(100);
		}
		// one that holds the signal back isn't waited for. One that took it is
		if (!request.done.load(std::memory_order_acquire) && request.open.exchange(false, std::memory_order_acq_rel))
			return false;
		while (!request.done.load(std::memory_order_acquire))
			Sleep(100);
		return request.hooked;
	}
#endif
}
