#pragma once

#include "editor/runs.h"

#include "hammer/hammermesh.h"

#include <algorithm>
#include <cstdint>
#include <span>
#include <vector>

namespace gmx::editor
{
	/// fn( i, array[which[i]] ) to change some values of an array, a page a thread. which is in order, each once
	template <class T, class Fn>
	void EachIn(hammermesh::Array<T>& array, std::span<const std::uint32_t> which, Fn&& fn)
	{
		constexpr auto bits = hammermesh::Array<T>::PageBits;
		std::vector<std::size_t> runs;
		for (std::size_t at = 0; at < which.size();)
		{
			runs.push_back(at);
			const auto end = static_cast<std::uint64_t>((which[at] >> bits) + 1) << bits;
			at = static_cast<std::size_t>(std::lower_bound(which.begin() + static_cast<std::ptrdiff_t>(at), which.end(), end) - which.begin());
		}
		runs.push_back(which.size());
		ForEach(runs.size() - 1, 1, which.size() > 4096 ? Threads::All : Threads::One, [&](std::size_t run) {
			const auto start = which[runs[run]] >> bits << bits;
			// its page is made its own here
			auto* page = &array.Write(start);
			for (auto i = runs[run]; i < runs[run + 1]; ++i)
				fn(i, page[which[i] - start]);
		});
	}
}
