#pragma once

#include <cstddef>

// What a weld (hk_Fixed_Constraint) costs every step, with AVX. Every one gives the bits vphysics.dll's own gives.
// The order they add up in differs between the Windows and Linux builds. No fused multiply-adds, they round differently

namespace gmx::vphysics::weld
{
	/// How each row of a constraint pushes one object, hk_Core_VMQ_Input
	struct Rows
	{
		int count;
		int unused4;
		/// 12 floats each: 3 of what it does to the speed, 3 to the spin from the 5th, and from the 9th which row it is
		float* rows;
		/// 4 floats each, the spin part through the object's inertia
		float* turned;
	};
	static_assert(offsetof(Rows, rows) == 0x8 && offsetof(Rows, turned) == 0x10);

	/// hk_Dense_Matrix
	struct Matrix
	{
		float* values;
		int columns;
		int rows;
		int stride;
	};
	static_assert(offsetof(Matrix, columns) == 0x8 && offsetof(Matrix, stride) == 0x10);

	/// hk_Fixed_Constraint::step_constraint. False when it isn't a whole weld, with nothing changed
	bool Step(const std::byte* constraint, std::byte* work, float strength, float damping);

	/// hk_Rigid_Body_Core::add_to_mass_matrix_inv. False when it isn't a weld's, with nothing changed
	bool AddToMassMatrix(std::byte* core, const Rows& rows, const Matrix& matrix, float* speeds);

	inline constexpr int LargestInverse = 8;
	/// inverse = matrix^-1, for up to LargestInverse rows. The matrix ends up as the DLL leaves it
	void Invert(float* matrix, std::ptrdiff_t stride, int size, float* inverse);
}
