#pragma once

#include "editor/parallel.h"

#include <algorithm>
#include <cstddef>

namespace gmx::editor
{
	enum class Threads
	{
		All,
		/// The one that asks
		One,
	};

	/// fn(i) for each i under count, a run of them at a time
	template <class Fn>
	void ForEach(std::size_t count, std::size_t run, Threads threads, Fn&& fn)
	{
		const std::size_t runs = (count + run - 1) / run;
		auto work = [&](std::size_t r) {
			const std::size_t end = std::min(count, (r + 1) * run);
			for (std::size_t i = r * run; i < end; ++i)
				fn(i);
		};
		if (threads == Threads::All && runs > 1)
			Parallel(runs, work);
		else
		{
			for (std::size_t r = 0; r < runs; ++r)
				work(r);
		}
	}
}
