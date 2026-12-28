#pragma once

#include "gmx/patching/site.h"

// vphysics.dll's sites for the step memory patch (step_memory_patch.h)
// Whole functions, so the blocks are laid out the way the patch takes them to be

namespace gmx::vphysics::sites
{
	/// sub_180072AE0 in 2026.09.17
	inline constexpr Site StepMemoryNewBlock = Site("IVP_U_Memory::neuer_sp_block")
		.WithSignature(Windows64,
			"48 89 5C 24 08 48 89 74 24 10 57 48 83 EC 20 8D 5A 1F B8 E0 FF FF FF 48 23 D8 BF D0 7F 00 00 48 8B F1 48 3B "
			"DF 48 0F 47 FB 8D 4F 30 E8 ?? ?? ?? ?? 48 8B 4E 08 48 89 08 48 89 46 08 48 83 C0 27 48 83 E0 E0 48 8D 0C 03 "
			"48 8B 5C 24 30 48 89 4E 10 48 8D 0C 38 48 89 4E 18 48 8B 74 24 38 48 83 C4 20 5F C3");

	/// sub_180072970
	inline constexpr Site StepMemoryGiveBack = Site("IVP_U_Memory::free_mem_transaction")
		.WithSignature(Windows64,
			"40 57 48 83 EC 20 48 8B F9 48 8B 49 08 48 85 C9 74 1F 48 89 5C 24 30 48 8B 19 48 3B 0F 74 0D E8 ?? ?? ?? ?? "
			"48 8B CB 48 85 DB 75 EB 48 8B 5C 24 30 48 8B 17 8B 4F 24 48 8D 42 27 48 83 E0 E0 48 89 47 10 85 C9 75 05 B9 "
			"E0 7F 00 00 48 03 C1 48 89 57 08 48 89 47 18 48 83 C4 20 5F C3");
}
