#pragma once

#include "gmx/patching/patch.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <string>

// What IVP needs for one group of touching objects comes from an IVP_U_Memory, which gives all but its first block back
// right after. A pile's contact matrices take megabytes, and Windows clears every page of those before it hands them out again.
// The blocks stay here for the next group instead, and go after a while without a pile.
// Only on Windows, glibc keeps them by itself

namespace gmx::vphysics
{
	struct StepMemorySites
	{
		/// IVP_U_Memory::neuer_sp_block and free_mem_transaction
		std::uintptr_t newBlock = 0;
		std::uintptr_t giveBack = 0;

		static std::expected<StepMemorySites, std::string> Locate(const ModuleImage& image);
	};

	struct StepMemoryCounts
	{
		/// Blocks that were still here, and ones the DLL had to make
		long long kept = 0;
		long long made = 0;
		/// Waiting for the next group
		std::size_t waiting = 0;
		std::size_t waitingBytes = 0;
	};

	class StepMemoryPatch final : public Patch
	{
	public:
		std::string_view Name() const override { return "vphysics keeps its step memory"; }
		std::string_view Module() const override { return "vphysics.dll"; }
		std::expected<void, std::string> Apply(const ModuleImage& image) override;
		static StepMemoryCounts Counts();
		/// Gives back what waits for longer than this. It happens by itself while physics runs
		static void DropAfter(double seconds);
		/// Back to the DLL's own, for the tests
		static void Remove();
	};
}
