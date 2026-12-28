#pragma once

#include "gmx/patching/patch.h"

#include <cstdint>
#include <expected>
#include <string>

// IVP's contact solver, with contact_solver_math.h's sums in place of its own. The results are the same to the bit.
// Big piles are nearly all solver: it works on a matrix of every contact against every other

namespace gmx::vphysics
{
	struct ContactSolverSites
	{
		/// IVP_Linear_Constraint_Solver::init_and_solve_lc, solve_lc's checks and its two products
		std::uintptr_t solve = 0;
		std::uintptr_t stable = 0;
		std::uintptr_t multiplyActive = 0;
		/// IVP_Great_Matrix_Many_Zero::mult_aligned
		std::uintptr_t multiply = 0;
		/// IVP_Incr_L_U_Matrix::mult_vec_with_L and solve_vec_with_U
		std::uintptr_t multiplyLower = 0;
		std::uintptr_t solveUpper = 0;
		/// Adds a multiple of a row to another. Not on Linux
		std::uintptr_t addRow = 0;

		static std::expected<ContactSolverSites, std::string> Locate(const ModuleImage& image);
	};

	class ContactSolverPatch final : public Patch
	{
	public:
		std::string_view Name() const override { return "vphysics fast contact solver"; }
		std::string_view Module() const override { return "vphysics.dll"; }
		std::expected<void, std::string> Apply(const ModuleImage& image) override;
		/// Back to the DLL's own, for the tests
		static void Remove();
	};
}
