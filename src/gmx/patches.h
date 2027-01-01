#pragma once

#include "gmx/patching/patch_registry.h"

#include <string_view>

namespace gmx
{
	enum class Host
	{
		/// srcds: the server half
		Dedicated,
		/// The game: the client half, and the server half for its own server (singleplayer, listen)
		Game,
	};

	/// Physics runs on vphysics' own code where GMX has something faster
	inline constexpr std::string_view NoPhysicsSpeedupsOption = "-gmx_no_physics_speedups";
	/// The client goes through its entities as the game does
	inline constexpr std::string_view NoEntitySpeedupsOption = "-gmx_no_entity_speedups";

	/// Every GMX patch for the host. The game and the harness both apply this list.
	/// In the game only the server half follows GMX's switch (activation.h); the client half is always hooked.
	/// Physics speedups are always hooked on both
	void AddPatches(PatchRegistry& registry, Host host);
}
