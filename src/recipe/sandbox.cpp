#include "recipe/sandbox.h"

#include "recipe/embedded.h"
#include "recipe/steps.h"

extern "C"
{
#include "lua.h"
}

#include <stdexcept>

namespace gmx::recipe
{
	namespace
	{
		extern "C" void RecipeRow(const Kit* kit, std::uint32_t index, double distance, double* out)
		{
			const auto* run = static_cast<const Run*>(kit);
			if (index >= run->roads.Count())
				return;
			const Road& road = run->roads[index];
			const auto row = road.At(distance);
			const DVector deck = Road::DeckPoint(road, row, 0.0);
			for (const DVector& v : {deck, row.right, row.up, row.tangent})
			{
				*out++ = v.x;
				*out++ = v.y;
				*out++ = v.z;
			}
			*out = row.flRadius;
		}
	}

	bool Decide(const std::vector<curvegeometry::JoinCurve>& curves, const std::vector<Script>& scripts, const std::vector<std::string>& functions,
		const Limits& limits, std::vector<curvegeometry::CurveJoins>& out, std::string& error, const Square* only, unsigned threads)
	{
		Run run(curves, limits.stepBytes, only, threads);
		List* roads = run.lists.Make(9);
		for (std::size_t r = 0; r < run.roads.Count(); ++r)
		{
			double* record = roads ? run.lists.Add(*roads) : nullptr;
			if (!record)
			{
				error = "out of memory";
				return false;
			}
			const Road& road = run.roads[r];
			const double values[] = {road.deck0, road.deck1, road.deckY, road.wide[0], road.wide[1], road.high, road.down, road.From(), road.To()};
			std::copy(std::begin(values), std::end(values), record);
		}

		void* const calls[] = {reinterpret_cast<void*>(&RecipeRow), roads};
		const auto state = State::Make(run, embedded::decide, embedded::decideSize, calls, scripts, limits, error);
		const auto push = [&](lua_State* L) {
			lua_createtable(L, static_cast<int>(functions.size()), 0);
			for (std::size_t i = 0; i < functions.size(); ++i)
			{
				lua_pushlstring(L, functions[i].data(), functions[i].size());
				lua_rawseti(L, -2, static_cast<int>(i) + 1);
			}
			return 1;
		};
		if (!state || !state->Call(push, limits.seconds, error))
			return false;
		out = run.Finish();
		return true;
	}

	const std::vector<Script>& JunctionScripts()
	{
		static const std::vector<Script> scripts = {
			{"junctions", std::string(embedded::junctions, embedded::junctionsSize)},
			{"merges", std::string(embedded::merges, embedded::mergesSize)},
			{"crossings", std::string(embedded::crossings, embedded::crossingsSize)},
		};
		return scripts;
	}

	const std::vector<std::string>& JunctionFunctions()
	{
		static const std::vector<std::string> functions = {"Cross", "Make", "Merge"};
		return functions;
	}

	std::vector<curvegeometry::CurveJoins> Junctions(const std::vector<curvegeometry::JoinCurve>& curves)
	{
		std::vector<curvegeometry::CurveJoins> joins;
		std::string error;
		if (!curves.empty() && !DecideInSquares(curves, JunctionScripts(), JunctionFunctions(), Limits(), joins, error))
			throw std::runtime_error("junctions: " + error);
		return joins;
	}

	std::vector<curvegeometry::CurveJoins> JunctionsOnThisThread(const std::vector<curvegeometry::JoinCurve>& curves)
	{
		std::vector<curvegeometry::CurveJoins> joins;
		std::string error;
		if (!curves.empty() && !Decide(curves, JunctionScripts(), JunctionFunctions(), Limits(), joins, error, nullptr, 1))
			throw std::runtime_error("junctions: " + error);
		return joins;
	}
}
