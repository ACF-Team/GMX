#pragma once

#include "gmx/hooking/detour.h"
#include "gmx/platform/process.h"
#include "gmx/platform/windows/pe_image.h"
#include "gmx/vphysics/polysoup_patch.h"
#include "gmx/vphysics/static_objects.h"
#include "gmx/vphysics/vphysics_patch.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <vector>
#include <windows.h>

// The game's own vphysics.dll in the test process

/// The world entities' names, as FindWorldEntity looks for them
class CWorld
{
public:
	virtual ~CWorld() = default;
};
class C_World
{
public:
	virtual ~C_World() = default;
};

namespace gmx::vphysics::test
{
	/// Loads it once, with a surface and its objects' places in double. False when the game isn't there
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
			if (!DoubleInterfacePatch().Apply(platform::windows::ImageFromBase(module, "vphysics.dll")))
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
			return true;
		}();
		return loaded;
	}

	/// GMX's polysoup patch while it's there. Other tests read the DLL as it ships
	class PatchedPolysoups
	{
	public:
		PatchedPolysoups()
		{
			auto image = platform::windows::ImageFromBase(GetModuleHandleW(L"vphysics.dll"), "vphysics.dll");
			if (auto sites = PolysoupSites::Locate(image))
			{
				search_ = reinterpret_cast<std::byte*>(sites->search);
				std::memcpy(shipped_.data(), search_, shipped_.size());
			}
			patched_ = search_ && PolysoupPatch().Apply(image).has_value();
		}
		~PatchedPolysoups()
		{
			if (search_)
				platform::WriteCode(search_, shipped_);
		}
		PatchedPolysoups(const PatchedPolysoups&) = delete;
		PatchedPolysoups& operator=(const PatchedPolysoups&) = delete;

		explicit operator bool() const { return patched_; }

	private:
		std::byte* search_ = nullptr;
		std::array<std::byte, 64> shipped_{};
		bool patched_ = false;
	};

	/// A collide as vphysics writes it to a file
	inline std::vector<char> BytesOf(void* collide)
	{
		constexpr int CollideSizeSlot = 17, CollideWriteSlot = 18;
		auto* collision = PhysicsInterfaces().collision;
		std::vector<char> bytes(static_cast<std::size_t>(Virtual<int (*)(void*, void*)>(collision, CollideSizeSlot)(collision, collide)));
		Virtual<int (*)(void*, char*, void*, bool)>(collision, CollideWriteSlot)(collision, bytes.data(), collide, false);
		return bytes;
	}

	/// IVP's random numbers' seed: imul eax, [seed], 75 (vphysics.dll 0x18007d5c0 in 2026.09.17)
	inline std::uint32_t* RandomSeed()
	{
		auto code = platform::windows::ImageFromBase(GetModuleHandleW(L"vphysics.dll"), "vphysics.dll").code;
		const auto* bytes = reinterpret_cast<const std::uint8_t*>(code.data());
		for (std::size_t i = 0; i + 7 < code.size(); ++i)
		{
			if (bytes[i] != 0x6B || bytes[i + 1] != 0x05 || bytes[i + 6] != 75)
				continue;
			std::int32_t offset = 0;
			std::memcpy(&offset, bytes + i + 2, 4);
			return reinterpret_cast<std::uint32_t*>(const_cast<std::uint8_t*>(bytes + i + 7 + offset));
		}
		return nullptr;
	}

	inline void DestroyCollide(void* collide)
	{
		auto* collision = PhysicsInterfaces().collision;
		Virtual<void (*)(void*, void*)>(collision, PhysicsSlots().destroyCollide)(collision, collide);
	}

	inline void* CreateEnvironment()
	{
		constexpr int CreateEnvironmentSlot = 5;
		auto* physics = PhysicsInterfaces().physics;
		return Virtual<void* (*)(void*)>(physics, CreateEnvironmentSlot)(physics);
	}

	inline void DestroyEnvironment(void* environment)
	{
		auto* physics = PhysicsInterfaces().physics;
		Virtual<void (*)(void*, void*)>(physics, PhysicsSlots().destroyEnvironment)(physics, environment);
	}

	inline void* BoxCollide(float half)
	{
		const Vector3f mins{-half, -half, -half}, maxs{half, half, half};
		auto* collision = PhysicsInterfaces().collision;
		return Virtual<void* (*)(void*, const Vector3f*, const Vector3f*)>(collision, PhysicsSlots().bBoxToCollide)(collision, &mins, &maxs);
	}

	/// The world's own object, which the game makes before any other
	inline void* AddWorld(void* environment, bool client)
	{
		static CWorld world;
		static C_World clientWorld;
		static void* box = BoxCollide(8.0f);
		const Vector3f below{0.0f, 0.0f, -60000.0f}, zero{};
		ObjectParams params;
		params.gameData = client ? static_cast<void*>(&clientWorld) : &world;
		return Virtual<CreatePolyObjectFn>(environment, PhysicsSlots().createPolyObjectStatic)(environment, box, 0, &below, &zero, &params);
	}

	inline std::vector<void*> ObjectsIn(void* environment)
	{
		int count = 0;
		auto* const* objects = Virtual<GetObjectListFn>(environment, PhysicsSlots().getObjectList)(environment, &count);
		return {objects, objects + count};
	}
}
