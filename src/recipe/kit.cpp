#include "recipe/kit.h"

#include "recipe/parallel.h"

#include <cmath>
#include <cstring>

namespace gmx::recipe
{
	std::uint32_t Kit::Do(int step, const double* numbers, List* const* given)
	{
		if (budget.Stopped())
			return Fail(budget.Why());
		budget.StartStep();
		const auto made = DoStep(step, numbers, given);
		LetGo();
		return made;
	}

	void Kit::LetGo()
	{
		for (List* list : droppedLists_)
			lists.Drop(*list);
		droppedLists_.clear();
	}

	std::uint32_t Kit::Fail(const char* why)
	{
		error = why;
		return Failed;
	}

	bool Kit::Index(double number, double first, std::size_t count, std::size_t& index)
	{
		const double at = number - first;
		// also false for what's no number
		if (!(at >= 0.0 && at < static_cast<double>(count)) || at != std::floor(at))
			return false;
		index = static_cast<std::size_t>(at);
		return true;
	}

	std::uint32_t Kit::Sort(List& list, const double* fields)
	{
		if (budget.Stopped())
			return Fail(budget.Why());
		budget.StartStep();
		std::vector<std::size_t> by;
		for (int i = 0; i < 3; ++i)
		{
			std::size_t field;
			if (Index(fields[i], 0.0, list.stride, field))
				by.push_back(field);
			else if (fields[i] != -1.0)
				return Fail("no such field");
		}
		if (!budget.TakeForStep(static_cast<std::uint64_t>(list.count) * (list.stride + 1) * sizeof(double)))
			return Fail(budget.Why());
		std::vector<std::uint32_t> order(list.count);
		for (std::uint32_t i = 0; i < list.count; ++i)
			order[i] = i;
		// what's no number goes last: an order that makes no sense would send the sort anywhere
		auto compare = [](double a, double b) {
			const bool x = a != a, y = b != b;
			if (x || y)
				return x == y ? 0 : x ? 1 : -1;
			return a < b ? -1 : a > b ? 1 : 0;
		};
		ParallelSort(budget, order, [&](std::uint32_t a, std::uint32_t b) {
			for (auto field : by)
			{
				if (const int way = compare(list.At(a)[field], list.At(b)[field]))
					return way < 0;
			}
			return a < b;
		});
		const Records was(list.data, list.data + static_cast<std::size_t>(list.count) * list.stride);
		for (std::uint32_t i = 0; i < list.count; ++i)
			std::memcpy(list.At(i), &was[static_cast<std::size_t>(order[i]) * list.stride], list.stride * sizeof(double));
		return list.count;
	}
}
