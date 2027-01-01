#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

// What the game's lists of entities need to stay quick with thousands in them (entity_lists_patch.h)

namespace gmx::client
{
	/// Which of some of the things in the map's leaves are in each. In the order they came, the game's own lists have the newest first
	class LeafMembers
	{
	public:
		void Add(int leaf, std::uint16_t member)
		{
			if (leaf < 0)
				return;
			if (static_cast<std::size_t>(leaf) >= members_.size())
				members_.resize(static_cast<std::size_t>(leaf) + 1);
			members_[static_cast<std::size_t>(leaf)].push_back(member);
			leaves_[member].push_back(leaf);
		}

		/// From every leaf
		void Remove(std::uint16_t member)
		{
			const auto at = leaves_.find(member);
			if (at == leaves_.end())
				return;
			for (const int leaf : at->second)
				std::erase(members_[static_cast<std::size_t>(leaf)], member);
			leaves_.erase(at);
		}

		std::span<const std::uint16_t> In(int leaf) const
		{
			if (leaf < 0 || static_cast<std::size_t>(leaf) >= members_.size())
				return {};
			return members_[static_cast<std::size_t>(leaf)];
		}

		void Clear()
		{
			members_.clear();
			leaves_.clear();
		}

	private:
		std::vector<std::vector<std::uint16_t>> members_;
		std::unordered_map<std::uint16_t, std::vector<int>> leaves_;
	};

	/// CClientLeafSystem::SortEntities' order of entities by their distance, the furthest last, to the last one: it goes through
	/// every fourth, every second and then all with an insertion sort, which takes as many steps as there are pairs. Each of those
	/// keeps the order of the ones as far off as each other. False for distances that can't be compared, with nothing done
	template <class Entry>
	bool SortLikeTheGame(std::span<float> distances, std::span<Entry> entries)
	{
		if (std::ranges::any_of(distances, [](float distance) { return std::isnan(distance); }))
			return false;
		thread_local std::vector<std::pair<float, Entry>> some;
		for (std::size_t step = 4; step > 0; step /= 2)
		{
			some.clear();
			for (std::size_t i = 0; i < entries.size(); i += step)
				some.emplace_back(distances[i], entries[i]);
			std::ranges::stable_sort(some, {}, &std::pair<float, Entry>::first);
			for (std::size_t i = 0; i < some.size(); ++i)
				std::tie(distances[i * step], entries[i * step]) = some[i];
		}
		return true;
	}
}
