#pragma once

#include "gmx/patching/patch.h"

#include <cstdint>
#include <expected>
#include <string>

// Welds, with weld_math.h's sums in place of vphysics' own. The results are the same to the bit.
// Every weld is solved several times a step, and vphysics does it one number at a time

namespace gmx::vphysics
{
	struct WeldSites
	{
		/// hk_Fixed_Constraint::step_constraint
		std::uintptr_t step = 0;
		/// hk_Rigid_Body_Core::add_to_mass_matrix_inv
		std::uintptr_t massMatrix = 0;
		/// hk_Dense_Matrix_Util's, of any size on Windows and of 6 rows on Linux
		std::uintptr_t invert = 0;

		static std::expected<WeldSites, std::string> Locate(const ModuleImage& image);
	};

	class WeldPatch final : public Patch
	{
	public:
		std::string_view Name() const override { return "vphysics fast welds"; }
		std::string_view Module() const override { return "vphysics.dll"; }
		std::expected<void, std::string> Apply(const ModuleImage& image) override;
		/// Back to the DLL's own, for the tests
		static void Remove();
	};
}
