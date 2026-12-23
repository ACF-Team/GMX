#pragma once

#include "hammer/curvegeometry.h"

#include <cstdint>
#include <string>
#include <vector>

// Recipes' Lua: a LuaJIT of GMX's own, apart from the game's. A script gets lists, shapes and steps (lua/host.lua), never
// ffi, files or a way out

namespace gmx::recipe
{
	struct Limits
	{
		/// Lists and shapes, and Lua's own memory
		std::int64_t stepBytes = std::int64_t{8} << 30;
		std::size_t luaBytes = std::size_t{1} << 30;
		double seconds = 1800.0;
		/// Off for the same without LuaJIT's compiler
		bool compile = true;
		/// Trusted Lua that runs before the scripts with what they get and what's under it, for tests
		std::string extend;
	};

	/// One file of a recipe. They run in order and see each other's globals. Then its functions are called in order
	struct Script
	{
		std::string name, text;
	};

	struct Square;

	/// What the scripts make of curves. False with why
	/// only: a part of the map, the rest is left out (recipe/curves.h). threads: how many it can use, 0 for one a core
	bool Decide(const std::vector<curvegeometry::JoinCurve>& curves, const std::vector<Script>& scripts, const std::vector<std::string>& functions,
		const Limits& limits, std::vector<curvegeometry::CurveJoins>& out, std::string& error, const Square* only = nullptr, unsigned threads = 0);

	/// Decide for a big map: a square of it at a time on every core, each with the curves around it. The same comes of it
	/// when the scripts look no further than Around and cut what's long at the same places wherever they start.
	/// limits are a square's
	bool DecideInSquares(const std::vector<curvegeometry::JoinCurve>& curves, const std::vector<Script>& scripts, const std::vector<std::string>& functions,
		const Limits& limits, std::vector<curvegeometry::CurveJoins>& out, std::string& error, double size = 524288.0);

	/// The recipe roads with Junctions come with: pads with round corners, sidewalks, driveways, merges and tapers
	const std::vector<Script>& JunctionScripts();
	const std::vector<std::string>& JunctionFunctions();

	/// JunctionScripts' for ResolveFile. Throws what went wrong
	std::vector<curvegeometry::CurveJoins> Junctions(const std::vector<curvegeometry::JoinCurve>& curves);
	/// For a few curves, by those who have a thread a core already
	std::vector<curvegeometry::CurveJoins> JunctionsOnThisThread(const std::vector<curvegeometry::JoinCurve>& curves);
}
