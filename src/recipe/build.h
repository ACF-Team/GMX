#pragma once

#include "recipe/state.h"
#include "recipe/liquid.h"

#include "gmxrecipes.h"
#include "gmxsweep.h"

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

// The half of recipes that builds: triangles from a square's lists alone, as the map's played. It never looks at another
// square, and the same lists make the same triangles on every machine

namespace gmx::recipe
{
	/// How much of a square is made
	enum class Detail
	{
		/// As it is near, with what's solid
		Near,
		/// A little way off, nothing in it solid
		Plain,
		/// Further, or a square over level 0
		Far,
	};

	/// One recipe of a map. Any thread
	class Builder
	{
	public:
		/// materials: how many the map has
		Builder(gmxrecipes::Recipe recipe, std::uint32_t materials);
		~Builder();
		Builder(const Builder&) = delete;
		Builder& operator=(const Builder&) = delete;

		/// A block's triangles added to out. sweeps: how many the square has. finest: what's narrower than this many units is
		/// too small to see from where it's drawn. False with why, out as it was then
		bool Build(const std::vector<std::uint8_t>& block, std::uint32_t sweeps, Detail detail, gmxsweep::Cell& out, std::string& error, double finest = 0.0);

		/// A block's liquids, the same way. Their bodies are those of the recipe's own Whole, from 0
		bool Surface(const std::vector<std::uint8_t>& block, Detail detail, LiquidSurface& out, std::string& error, double finest = 0.0);

		/// What it has for the whole map, added to out. False with why, out as it was then
		bool Whole(Liquids& out, std::string& error);

		/// The materials it can draw with
		const std::vector<std::uint32_t>& Materials() const { return drawn_; }
		const std::string& Name() const { return recipe_.name; }
		/// Whether it can have liquids
		bool Liquid() const { return recipe_.steps >= 2; }
		/// gmxmap::Recipe's
		std::uint32_t FarLevels() const { return recipe_.farLevels; }

		/// For tests, before the first Build
		Limits limits;

	private:
		class Worker;

		std::unique_ptr<Worker> Take(std::string& error);
		/// Into one of mesh and surface. What's in it afterwards is no good when it's false
		bool Make(const std::vector<std::uint8_t>& block, std::uint32_t sweeps, Detail detail, double finest, gmxsweep::Cell* mesh, LiquidSurface* surface, std::string& error);

		gmxrecipes::Recipe recipe_;
		std::uint32_t materials_;
		std::vector<std::uint32_t> sharedCounts_, drawn_;
		std::mutex mutex_;
		/// Those nobody's using
		std::vector<std::unique_ptr<Worker>> workers_;
	};
}
