#include "recipe/sandbox.h"

#include "recipe/embedded.h"
#include "recipe/steps.h"

extern "C"
{
#include "lua.h"
}

#include <algorithm>
#include <cmath>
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

		extern "C" void RecipeSetting(Kit* kit, const char* name, double usual, double least, double most)
		{
			static_cast<Run*>(kit)->settings.push_back({name, usual, least, most});
		}

		/// A road's own value of a setting
		double ValueOf(const std::vector<std::pair<std::string, double>>& values, const std::string& key, const Setting& setting)
		{
			for (const auto& [name, value] : values)
			{
				if (name == key && std::isfinite(value))
					return std::clamp(value, setting.least, setting.most);
			}
			return setting.usual;
		}

		/// The roads as lua/decide.lua has them, then their settings
		extern "C" int RecipeRoads(Kit* kit, List* list)
		{
			auto* run = static_cast<Run*>(kit);
			constexpr std::size_t Own = 9;
			std::vector<std::string> keys;
			for (const Setting& setting : run->settings)
				keys.push_back(run->prefix + setting.name);
			if (list->stride != Own + keys.size() || !run->lists.Need(*list, run->roads.Count()))
				return 0;
			for (std::size_t r = 0; r < run->roads.Count(); ++r)
			{
				const Road& road = run->roads[r];
				const double values[Own] = {road.deck0, road.deck1, road.deckY, road.wide[0], road.wide[1], road.high, road.down, road.From(), road.To()};
				double* record = std::copy(std::begin(values), std::end(values), run->lists.Add(*list));
				for (std::size_t s = 0; s < keys.size(); ++s)
					*record++ = ValueOf(run->roads.CurveOf(road).pSettings->recipeValues, keys[s], run->settings[s]);
			}
			return 1;
		}

		bool Call(Run& run, const std::vector<Script>& scripts, const std::vector<std::string>& functions, const Limits& limits, std::string& error)
		{
			run.prefix = scripts.empty() ? "" : scripts.front().name + ".";
			void* const calls[] = {reinterpret_cast<void*>(&RecipeRow), reinterpret_cast<void*>(&RecipeSetting), reinterpret_cast<void*>(&RecipeRoads)};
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
			return state && state->Call(push, limits.seconds, error);
		}
	}

	bool Decide(const std::vector<curvegeometry::JoinCurve>& curves, const std::vector<Script>& scripts, const std::vector<std::string>& functions,
		const Limits& limits, std::vector<curvegeometry::CurveJoins>& out, std::string& error, const Square* only, unsigned threads)
	{
		Run run(curves, limits.stepBytes, only, threads);
		if (!Call(run, scripts, functions, limits, error))
			return false;
		out = run.Finish();
		return true;
	}

	std::vector<Setting> SettingsOf(const std::vector<Script>& scripts, std::string& error)
	{
		const std::vector<curvegeometry::JoinCurve> none;
		Limits limits;
		limits.compile = false;
		limits.seconds = 10.0;
		Run run(none, limits.stepBytes, nullptr, 1);
		if (!Call(run, scripts, {}, limits, error))
			return {};
		return std::move(run.settings);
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

	const std::vector<Setting>& LiquidSettings()
	{
		static const std::vector<Setting> settings = {
			{"width", 256.0, 1.0, 1e6},
			{"depth", 128.0, 0.0, 1e5},
			{"flow", 100.0, -1e5, 1e5},
			{"downstream", 1.0, 0.0, 1.0},
		};
		return settings;
	}

	bool HasSetting(const std::string& key)
	{
		static const std::vector<std::string> keys = [] {
			std::string error;
			std::vector<std::string> all;
			for (const Setting& setting : SettingsOf(JunctionScripts(), error))
				all.push_back(JunctionScripts().front().name + "." + setting.name);
			for (const Setting& setting : LiquidSettings())
				all.push_back("liquid." + setting.name);
			return all;
		}();
		return std::ranges::find(keys, key) != keys.end();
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
