#pragma once

#include "recipe/budget.h"
#include "recipe/list.h"

#include <cstdint>
#include <string>
#include <vector>

namespace gmx::recipe
{
	/// What a recipe's Lua works with: its lists and the steps of one half of a recipe
	class Kit
	{
	public:
		static constexpr std::uint32_t Failed = 0xFFFFFFFFu;

		/// threads: as Budget's
		explicit Kit(std::int64_t bytes, unsigned threads = 0) : budget(bytes, threads), lists(budget) {}
		virtual ~Kit() = default;
		Kit(const Kit&) = delete;
		Kit& operator=(const Kit&) = delete;

		/// How many it made, or a shape's number. Failed with error set when it can't
		std::uint32_t Do(int step, const double* numbers, List* const* given);
		/// By up to three fields, -1 for no more. Those the same stay as they are
		std::uint32_t Sort(List& list, const double* fields);

		/// Something no script has any more. Its memory goes after the next step: that can be the one it was handed to last
		void Drop(List* list) { droppedLists_.push_back(list); }
		virtual void DropShape(std::uint32_t) {}
		/// Lets go of what was dropped, when no step is on its way
		virtual void LetGo();

		Budget budget;
		Lists lists;
		std::string error;

	protected:
		using Records = std::vector<double>;

		virtual std::uint32_t DoStep(int step, const double* numbers, List* const* given) = 0;

		std::uint32_t Fail(const char* why);
		/// A number from a script as a place in something with count: a whole one from first on. False when it isn't
		static bool Index(double number, double first, std::size_t count, std::size_t& index);

	private:
		std::vector<List*> droppedLists_;
	};
}
