#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <vector>

/// The text of a VMF: chunks of keys and values, and of more chunks
namespace gmx::editor::vmf
{
	/// A key and its value, or a chunk. What's in a chunk comes right after it
	struct Item
	{
		std::string_view name;
		std::string_view value;
		/// Past the last item in a chunk. 0 for a key
		std::uint32_t end = 0;

		bool IsChunk() const { return end != 0; }
	};
	using Items = std::vector<Item>;

	struct Range
	{
		std::size_t first = 0;
		std::size_t last = 0;
	};

	/// Chunks deeper in others than this are refused
	inline constexpr std::size_t MostDepth = 32;

	/// Points into the text. An error says which line
	std::expected<Items, std::string> Read(std::string_view text);

	inline Range AllOf(const Items& items) { return {0, items.size()}; }
	inline Range Inside(const Items& items, std::size_t chunk) { return {chunk + 1, items[chunk].end}; }

	/// fn(i) for the items of a range, without those inside its chunks
	template <class Fn>
	void ForEach(const Items& items, Range range, Fn&& fn)
	{
		for (auto i = range.first; i < range.last; i = items[i].IsChunk() ? items[i].end : i + 1)
			fn(i);
	}

	/// Whatever their case
	bool Same(std::string_view a, std::string_view b);

	/// The numbers in a text, brackets skipped, until something isn't one. How many
	std::size_t Numbers(std::string_view text, std::span<double> out);
	/// Exactly as many numbers as asked for and nothing else
	bool OnlyNumbers(std::string_view text, std::span<double> out);
	/// 0 for what isn't one
	std::int64_t Whole(std::string_view text);
}
