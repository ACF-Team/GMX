#pragma once

#include "gmx/patching/patch.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <string>

// IVP predicts the next hit, or change of closest features, of every two pieces near each other, again after every hit of
// either's object. Props of many pieces jammed into each other are nearly all that: each solve narrows a hit down over some
// 30 rounds, and another hit throws nearly all of them away before they come.
// The solver has hit_solver_math.h's sums, shares what a pair's solves have in common, and narrows a hit down only until it's
// known which is the pair's first. That one waits in the event list at the earliest it can be, and is only worked out when
// time gets there. Every hit that happens has the time it has in the DLL, to the bit, in the same order.
// Needs the event list patch

namespace gmx::vphysics
{
	struct HitSolverSites
	{
		/// IVP_3D_Solver::find_first_t_for_value_max_dev
		std::uintptr_t solve = 0;
		/// IVP_Mindist_Event_Solver::next_event_default_poly_poly
		std::uintptr_t solvePair = 0;
		/// IVP_Event_Manager_Standard::simulate_time_events, and IVP_Environment's current time's setter it calls
		std::uintptr_t runEvents = 0;
		std::uintptr_t setTime = 0;
		/// IVP_Real_Object::calc_at_matrix, and what it turns with
		std::uintptr_t matrixAt = 0;
		std::uintptr_t sine = 0;
		std::uintptr_t arcCosine = 0;
		/// The solvers' get_value, by hit_solver::Kind
		std::array<std::uintptr_t, 9> measures{};

		static std::expected<HitSolverSites, std::string> Locate(const ModuleImage& image);
	};

	struct HitSolverCounts
	{
		/// Hits left waiting, and of those the ones time got to
		long long waited = 0;
		long long workedOut = 0;
		/// Waiting now, in every environment
		int waiting = 0;
		/// Paces that came from a hit before them, while they're checked, and those the DLL worked out differently
		long long paces = 0;
		long long wrongPaces = 0;
	};

	class HitSolverPatch final : public Patch
	{
	public:
		std::string_view Name() const override { return "vphysics fast hit prediction"; }
		std::string_view Module() const override { return "vphysics.dll"; }
		std::expected<void, std::string> Apply(const ModuleImage& image) override;
		/// Back to the DLL's own, for the tests. No environment made while it was there may be left
		static void Remove();
		static HitSolverCounts Counts();
		/// For the tests. A pace is off by a bit at most, and hardly ever changes a hit
		static void CheckPaces(bool check);
	};
}
