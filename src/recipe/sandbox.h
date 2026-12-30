#pragma once

#include "recipe/state.h"

#include "hammer/curvegeometry.h"

#include <cstdint>
#include <string>
#include <vector>

// The half of recipes that decides: what curves near each other make of it, in the editor or as a map's compiled

namespace gmx::recipe
{
	struct Square;

	/// What a mapper can set of a recipe, each curve its own
	struct Setting
	{
		std::string name;
		double usual, least, most;
	};

	/// What the scripts make of curves: they're run, then their functions called in order. False with why
	/// only: a part of the map, the rest is left out (recipe/curves.h). threads: how many it can use, 0 for one a core
	bool Decide(const std::vector<curvegeometry::JoinCurve>& curves, const std::vector<Script>& scripts, const std::vector<std::string>& functions,
		const Limits& limits, std::vector<curvegeometry::CurveJoins>& out, std::string& error, const Square* only = nullptr, unsigned threads = 0);

	/// The settings scripts have. A curve's own values are in its Settings::recipeValues under the first script's name, as
	/// "junctions.corner". None with why
	std::vector<Setting> SettingsOf(const std::vector<Script>& scripts, std::string& error);

	/// Decide for a big map: a square of it at a time on every core, each with the curves around it. The same comes of it
	/// when the scripts look no further than Around and cut what's long at the same places wherever they start.
	/// limits are a square's
	bool DecideInSquares(const std::vector<curvegeometry::JoinCurve>& curves, const std::vector<Script>& scripts, const std::vector<std::string>& functions,
		const Limits& limits, std::vector<curvegeometry::CurveJoins>& out, std::string& error, double size = 524288.0);

	/// The recipe roads with Junctions come with: pads with round corners, sidewalks, driveways, merges and tapers
	const std::vector<Script>& JunctionScripts();
	const std::vector<std::string>& JunctionFunctions();
	/// A liquid's: "liquid.width" and the like
	const std::vector<Setting>& LiquidSettings();
	/// Whether a recipe GMX comes with has a setting of that name, "junctions.corner"
	bool HasSetting(const std::string& key);

	/// JunctionScripts' for ResolveFile. Throws what went wrong
	std::vector<curvegeometry::CurveJoins> Junctions(const std::vector<curvegeometry::JoinCurve>& curves);
	/// For a few curves, by those who have a thread a core already
	std::vector<curvegeometry::CurveJoins> JunctionsOnThisThread(const std::vector<curvegeometry::JoinCurve>& curves);
}
