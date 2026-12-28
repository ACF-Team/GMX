#pragma once

#include "gmx/hooking/detour.h"
#include "gmx/platform/windows/pe_image.h"
#include "gmx/vphysics/polysoup_patch.h"
#include "gmx/vphysics/static_objects.h"

#include <filesystem>
#include <vector>
#include <windows.h>

// The game's own vphysics.dll in the test process

namespace gmx::vphysics::test
{
	/// Loads it once, with a surface and GMX's polysoup patch. False when the game isn't there
	inline bool LoadGameVphysics()
	{
		static const bool loaded = [] {
			auto bin = std::filesystem::absolute(GMX_GAME_BIN_DIR);
			if (!std::filesystem::exists(bin / "vphysics.dll"))
				return false;
			// as GMX does at startup, before any detour
			Detour::FollowSwitch(true);
			SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
			AddDllDirectory(bin.c_str());
			auto module = LoadLibraryExW((bin / "vphysics.dll").c_str(), nullptr, LOAD_LIBRARY_SEARCH_DEFAULT_DIRS | LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR);
			if (!module || !PhysicsInterfaces().physics)
				return false;
			// what it warns about isn't these tests'
			if (auto tier0 = GetModuleHandleW(L"tier0.dll"))
			{
				using SpewFn = int (*)(int type, const char* text);
				if (auto setSpew = reinterpret_cast<void (*)(SpewFn)>(GetProcAddress(tier0, "SpewOutputFunc")))
					setSpew([](int, const char*) { return 1; });
			}
			constexpr int ParseSurfaceDataSlot = 1;
			auto* props = PhysicsInterfaces().surfaceProps;
			Virtual<int (*)(void*, const char*, const char*)>(props, ParseSurfaceDataSlot)(props, "test",
				"\"default\" { \"density\" \"2000\" \"elasticity\" \"0.25\" \"friction\" \"0.8\" }");
			return PolysoupPatch().Apply(platform::windows::ImageFromBase(module, "vphysics.dll")).has_value();
		}();
		return loaded;
	}

	/// A collide as vphysics writes it to a file
	inline std::vector<char> BytesOf(void* collide)
	{
		constexpr int CollideSizeSlot = 17, CollideWriteSlot = 18;
		auto* collision = PhysicsInterfaces().collision;
		std::vector<char> bytes(static_cast<std::size_t>(Virtual<int (*)(void*, void*)>(collision, CollideSizeSlot)(collision, collide)));
		Virtual<int (*)(void*, char*, void*, bool)>(collision, CollideWriteSlot)(collision, bytes.data(), collide, false);
		return bytes;
	}

	inline void DestroyCollide(void* collide)
	{
		auto* collision = PhysicsInterfaces().collision;
		Virtual<void (*)(void*, void*)>(collision, PhysicsSlots().destroyCollide)(collision, collide);
	}
}
