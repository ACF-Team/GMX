#include "gmx/vphysics/contact_solver_patch.h"

#include "gmx/hooking/detour.h"
#if !defined(_WIN32)
#include "gmx/hooking/linux/keep_registers.h"
#endif
#include "gmx/vphysics/contact_solver_math.h"
#include "gmx/vphysics/contact_solver_sites.h"

#include <cmath>
#include <cstddef>
#include <optional>
#include <utility>
#include <vector>

namespace gmx::vphysics
{
	namespace
	{
		/// IVP_Great_Matrix_Many_Zero
		struct GreatMatrix
		{
			double epsilon;
			int columns;
			int stride;
			double* values;
			double* desired;
			double* result;
		};
		static_assert(offsetof(GreatMatrix, columns) == 0x8 && offsetof(GreatMatrix, values) == 0x10 && offsetof(GreatMatrix, result) == 0x20);

		/// IVP_Incr_L_U_Matrix
		struct LuMatrix
		{
			double epsilon;
			double* lower;
			double* upper;
			std::byte unused18[0x18];
			double* out;
			double* temporary;
			double* input;
			int stride;
			int rows;
		};
		static_assert(offsetof(LuMatrix, out) == 0x30 && offsetof(LuMatrix, temporary) == 0x38 && offsetof(LuMatrix, input) == 0x40 &&
			offsetof(LuMatrix, stride) == 0x48 && offsetof(LuMatrix, rows) == 0x4C);

		/// IVP_Linear_Constraint_Solver
		struct Solver
		{
			std::byte unused0[0x10];
			double tolerance;
			std::byte unused18[0x8];
			double* matrix;
			double* desired;
			double* temporary;
			double* x;
			double* direction;
			double* acceleration;
			double* accelerationDelta;
			std::byte unused58[0x10];
			int* order;
			int* places;
			int size;
			int stride;
			int actives;
			int unused84;
			int current;
			std::byte unused8C[0x94];
			GreatMatrix full;
		};
		static_assert(offsetof(Solver, tolerance) == 0x10 && offsetof(Solver, matrix) == 0x20 && offsetof(Solver, x) == 0x38 &&
			offsetof(Solver, accelerationDelta) == 0x50 && offsetof(Solver, order) == 0x68 && offsetof(Solver, size) == 0x78 &&
			offsetof(Solver, actives) == 0x80 && offsetof(Solver, current) == 0x88 && offsetof(Solver, full) == 0x120);

		using SolveFn = int (*)(Solver* solver, double* matrix, double* desired, double* x, int size, int tryActives, void* memory);

		struct State
		{
			std::vector<Detour> detours;
			SolveFn solve = nullptr;
		};

		std::optional<State>& Installed()
		{
			static std::optional<State> state;
			return state;
		}

		/// The matrix init_and_solve_lc is on, which stays as it is until it returns
		thread_local contact_solver::SparseMatrix sparse;

		int SolveHook(Solver* solver, double* matrix, double* desired, double* x, int size, int tryActives, void* memory)
		{
			sparse.Build(matrix, size, size);
			int result = Installed()->solve(solver, matrix, desired, x, size, tryActives, memory);
			sparse.Clear();
			return result;
		}

		int StableHook(Solver* solver)
		{
			const int size = solver->size;
			double* sums = solver->temporary;
			if (!sparse.Holds(solver->matrix, solver->stride, size) || !sparse.MultiplyFromLast(solver->x, sums))
				contact_solver::MultiplyFromLast(solver->matrix, solver->stride, size, size, solver->x, sums);
			for (int i = 0; i < size; ++i)
				sums[i] = sums[i] - solver->desired[i];
			for (int i = 0; i < solver->actives; ++i)
			{
				if (std::fabs(sums[solver->order[i]]) > solver->tolerance)
					return 0;
			}
			for (int i = solver->actives; i < size; ++i)
			{
				int at = solver->order[i];
				if (std::fabs(sums[at] - solver->acceleration[at]) > solver->tolerance)
					return 0;
			}
			return 1;
		}

		void MultiplyActiveHook(Solver* solver)
		{
			const int actives = solver->actives;
			const int count = solver->size - actives;
			if (count <= 0)
				return;
			const double* matrix = solver->full.values;
			const int* rows = solver->order + actives;
			double* out = solver->accelerationDelta;
			if (!sparse.Holds(matrix, solver->stride, solver->size) ||
				!sparse.MultiplyPicked(rows, count, solver->order, actives, solver->direction, out))
				contact_solver::MultiplyPicked(matrix, solver->stride, rows, count, solver->order, actives, solver->direction, out);
			const int column = solver->order[solver->current];
			for (int i = 0; i < count; ++i)
				out[rows[i]] = out[rows[i]] + matrix[static_cast<std::ptrdiff_t>(rows[i]) * solver->stride + column];
		}

		void MultiplyHook(GreatMatrix* matrix)
		{
			if (!sparse.Holds(matrix->values, matrix->stride, matrix->columns) || !sparse.MultiplyInTurns(matrix->desired, matrix->result))
				contact_solver::MultiplyInTurns(matrix->values, matrix->stride, matrix->columns, matrix->desired, matrix->result);
		}

		void MultiplyLowerHook(LuMatrix* matrix)
		{
			contact_solver::MultiplyFromLast(matrix->lower, matrix->stride, matrix->rows, matrix->rows, matrix->input, matrix->temporary);
		}

		void SolveUpperHook(LuMatrix* matrix)
		{
			contact_solver::SolveUpper(matrix->upper, matrix->stride, matrix->rows, matrix->temporary, matrix->out);
		}

#if defined(_WIN32)
		/// The last one says both are aligned. They always are, to a double
		void AddRowHook(double* target, const double* row, double factor, int count, int)
		{
			contact_solver::AddMultipleRow(target, row, factor, count);
		}
#endif

		/// What goes in place of the DLL's function
		template <auto Hook>
		void* Replacement()
		{
#if defined(_WIN32)
			return reinterpret_cast<void*>(Hook);
#else
			return reinterpret_cast<void*>(&KeepRegisters<Hook>);
#endif
		}
	}

	std::expected<ContactSolverSites, std::string> ContactSolverSites::Locate(const ModuleImage& image)
	{
		ContactSolverSites found;
		for (auto [site, address] : {
				 std::pair{&sites::ContactSolve, &found.solve},
				 {&sites::ContactSolveStable, &found.stable},
				 {&sites::ContactSolveMultiplyActive, &found.multiplyActive},
				 {&sites::GreatMatrixMultiply, &found.multiply},
				 {&sites::LuMultiplyLower, &found.multiplyLower},
				 {&sites::LuSolveUpper, &found.solveUpper},
#if defined(_WIN32)
				 {&sites::AddMultipleRow, &found.addRow},
#endif
			 })
		{
			auto at = site->Resolve(image);
			if (!at)
				return std::unexpected(at.error());
			*address = at->Address();
		}
#if !defined(_WIN32)
		if (auto residual = sites::ContactSolveResidual.Resolve(image); !residual)
			return std::unexpected(residual.error());
#endif
		return found;
	}

	std::expected<void, std::string> ContactSolverPatch::Apply(const ModuleImage& image)
	{
		auto found = ContactSolverSites::Locate(image);
		if (!found)
			return std::unexpected(found.error());
		auto& state = Installed();
		state.emplace();
		auto hook = [&](std::uintptr_t target, void* replacement) -> std::expected<void, std::string> {
			auto detour = Detour::Create(reinterpret_cast<void*>(target), replacement);
			if (!detour)
				return std::unexpected(detour.error());
			state->detours.push_back(std::move(*detour));
			return {};
		};
		for (auto hooked : {
				 // its last argument is on the stack
				 hook(found->solve, reinterpret_cast<void*>(&SolveHook)),
				 hook(found->stable, Replacement<&StableHook>()),
				 hook(found->multiplyActive, Replacement<&MultiplyActiveHook>()),
				 hook(found->multiply, Replacement<&MultiplyHook>()),
				 hook(found->multiplyLower, Replacement<&MultiplyLowerHook>()),
				 hook(found->solveUpper, Replacement<&SolveUpperHook>()),
#if defined(_WIN32)
				 hook(found->addRow, Replacement<&AddRowHook>()),
#endif
			 })
		{
			if (!hooked)
			{
				state.reset();
				return hooked;
			}
		}
		state->solve = state->detours.front().Original<SolveFn>();
		for (auto& detour : state->detours)
		{
			if (auto enabled = detour.Enable(); !enabled)
			{
				state.reset();
				return enabled;
			}
		}
		return {};
	}

	void ContactSolverPatch::Remove()
	{
		Installed().reset();
	}
}
