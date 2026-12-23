#pragma once

#include "editor/parallel.h"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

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

	/// One when there are so few that waking the others takes longer
	inline Threads ThreadsFor(std::size_t count)
	{
		return count > 2048 ? Threads::All : Threads::One;
	}

	/// True for the first of the threads that asks
	inline bool First(std::uint8_t& flag)
	{
		std::atomic_ref<std::uint8_t> shared(flag);
		return !shared.load(std::memory_order_relaxed) && !shared.exchange(1, std::memory_order_relaxed);
	}

	/// fn(i, list) for each i under count, and all the lists together
	template <class Fn>
	std::vector<std::uint32_t> Collected(std::size_t count, Fn&& fn)
	{
		constexpr std::size_t run = 1024;
		std::vector<std::vector<std::uint32_t>> found((count + run - 1) / run);
		ForEach(count, run, ThreadsFor(count), [&](std::size_t i) { fn(i, found[i / run]); });
		if (found.size() == 1)
			return std::move(found.front());
		std::size_t total = 0;
		for (const auto& some : found)
			total += some.size();
		std::vector<std::uint32_t> all;
		all.reserve(total);
		for (const auto& some : found)
			all.insert(all.end(), some.begin(), some.end());
		return all;
	}
}
