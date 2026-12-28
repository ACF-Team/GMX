#include "gmx/boot.h"
#include "gmx/platform/cpu_features.h"

#include <cstdio>
#include <cwctype>
#include <string>
#include <string_view>
#include <windows.h>

namespace
{
	// This file is built without AVX so the check can run on any CPU
	void RequireCpu()
	{
#if defined(GMX_REQUIRES_AVX2)
		if (gmx::platform::CpuHasAvx2())
			return;

		const char* message = "[GMX] FATAL: this build needs a CPU with AVX2 and FMA\n";
		OutputDebugStringA(message);
		std::fputs(message, stderr);
		TerminateProcess(GetCurrentProcess(), 1);
#endif
	}

	/// -nogmx, quoted or not. Not platform::HasLaunchOption, which is in the AVX build
	bool NoGmx()
	{
		constexpr std::wstring_view option = L"-nogmx";
		std::wstring current;
		bool quoted = false;
		for (auto c : std::wstring_view(GetCommandLineW()))
		{
			if (c == L'"')
				quoted = !quoted;
			else if (!quoted && std::iswspace(c))
			{
				if (current == option)
					return true;
				current.clear();
			}
			else
				current.push_back(c);
		}
		return current == option;
	}
}

namespace
{
	void BootOnce()
	{
		static bool booted = false;
		if (booted || NoGmx())
			return;
		booted = true;
		RequireCpu();
		gmx::Boot();
	}
}

#if !defined(SWDS)
/// The game client's launcher.dll calls this right after loading gmx.dll. Hammer loads gmx.dll as an extension and
/// doesn't, so nothing patches Hammer's modules
extern "C" __declspec(dllexport) void GmxBoot()
{
	BootOnce();
}
#endif

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID)
{
	if (reason == DLL_PROCESS_ATTACH)
	{
		DisableThreadLibraryCalls(instance);
#if defined(SWDS)
		// the dedicated server loads ghostinj.dll itself, nothing would call an export
		BootOnce();
#endif
	}

	return TRUE;
}

/// The C runtime's entry point
extern "C" BOOL WINAPI _DllMainCRTStartup(HINSTANCE instance, DWORD reason, LPVOID reserved);

/// What the loader calls (/ENTRY). GMX's statics aren't destroyed when the process ends: they hold things of vphysics
/// and the engine, which are unloaded by then, and wait on threads that are gone
extern "C" BOOL WINAPI GmxEntry(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
	const bool processEnds = reason == DLL_PROCESS_DETACH && reserved;
	return processEnds ? TRUE : _DllMainCRTStartup(instance, reason, reserved);
}
