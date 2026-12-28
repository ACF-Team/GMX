#pragma once

#include "gmx/patching/patch.h"

#include <cstdint>
#include <expected>
#include <string>

// The box around a turned collide, which the game asks for whenever a prop moves. vphysics goes over each piece's points
// six times, once per side. Once is enough for the same numbers

namespace gmx::vphysics
{
	struct CollideBoundsSites
	{
		/// CPhysicsTrace::GetAABB
		std::uintptr_t bounds = 0;
		/// CTraceIVP's constructor: a collide at a place, with its matrices
		std::uintptr_t place = 0;

		static std::expected<CollideBoundsSites, std::string> Locate(const ModuleImage& image);
	};

	/// How many boxes came from here, and how many from the DLL after all
	struct CollideBoundsCounts
	{
		int ours = 0;
		int theirs = 0;
	};

	class CollideBoundsPatch final : public Patch
	{
	public:
		std::string_view Name() const override { return "vphysics fast collide bounds"; }
		std::string_view Module() const override { return "vphysics.dll"; }
		std::expected<void, std::string> Apply(const ModuleImage& image) override;
		/// Back to the DLL's own, for the tests
		static void Remove();
		static CollideBoundsCounts Counts();
	};
}
