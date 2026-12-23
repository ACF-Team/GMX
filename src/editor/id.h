#pragma once

#include <compare>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace gmx::editor
{
	/// An object's for good. Random, and never used again
	struct Id
	{
		std::uint64_t value = 0;

		static Id New();
		/// Has New give the same ones each time from here on, for tests. 0 for random ones again
		static void Repeat(std::uint64_t seed);
		/// 16 hex digits. Nothing for any other text
		static std::optional<Id> Parse(std::string_view text);
		std::string Text() const;

		constexpr explicit operator bool() const { return value != 0; }
		constexpr auto operator<=>(const Id&) const = default;
	};
}

template <>
struct std::hash<gmx::editor::Id>
{
	// random already
	std::size_t operator()(gmx::editor::Id id) const noexcept { return static_cast<std::size_t>(id.value); }
};
