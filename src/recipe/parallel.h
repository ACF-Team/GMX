#pragma once

#include "recipe/budget.h"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <thread>
#include <vector>

namespace gmx::recipe
{
	/// fn(i) for each i under count on every core the budget has, run of them at a time. What's left is skipped once the budget's gone
	template <class Fn>
	void ForEach(const Budget& budget, std::size_t count, std::size_t run, Fn fn)
	{
		std::atomic<std::size_t> next{0};
		auto work = [&] {
			for (std::size_t first; (first = next.fetch_add(run)) < count;)
			{
				for (std::size_t i = first; i < std::min(count, first + run) && !budget.Stopped(); ++i)
					fn(i);
			}
		};
		const std::size_t cores = budget.Threads();
		std::vector<std::thread> pool;
		for (std::size_t t = 1; t < std::min(cores, (count + run - 1) / run); ++t)
			pool.emplace_back(work);
		work();
		for (auto& thread : pool)
			thread.join();
	}

	/// std::sort, a part a core. The order has to tell any two apart for the same result everywhere
	template <class T, class Less>
	void ParallelSort(const Budget& budget, std::vector<T>& list, Less less)
	{
		const std::size_t cores = budget.Threads();
		if (list.size() < 65536 || cores < 2)
		{
			std::sort(list.begin(), list.end(), less);
			return;
		}
		std::vector<std::size_t> ends;
		for (std::size_t p = 0; p <= cores; ++p)
			ends.push_back(list.size() * p / cores);
		auto at = [&](std::size_t i) { return list.begin() + static_cast<std::ptrdiff_t>(i); };
		std::vector<std::thread> pool;
		for (std::size_t p = 0; p < cores; ++p)
			pool.emplace_back([&, p] { std::sort(at(ends[p]), at(ends[p + 1]), less); });
		for (auto& thread : pool)
			thread.join();
		while (ends.size() > 2)
		{
			pool.clear();
			std::vector<std::size_t> merged = {0};
			for (std::size_t p = 0; p + 1 < ends.size(); p += 2)
			{
				if (p + 2 < ends.size())
					pool.emplace_back([&, p] { std::inplace_merge(at(ends[p]), at(ends[p + 1]), at(ends[p + 2]), less); });
				merged.push_back(ends[std::min(p + 2, ends.size() - 1)]);
			}
			for (auto& thread : pool)
				thread.join();
			ends.swap(merged);
		}
	}
}
