#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace gmx::editor
{
	/// A key and what's held with it, written as Blender shows it: "Ctrl Shift Z", "Numpad 1"
	struct Key
	{
		std::string name;
		bool ctrl = false;
		bool shift = false;
		bool alt = false;

		static std::optional<Key> Parse(std::string_view text);
		std::string Text() const;

		bool operator==(const Key&) const = default;
	};
	using Keys = std::vector<Key>;

	/// Commas between them
	Keys ParseKeys(std::string_view text);
	std::string KeysText(const Keys& keys);
}
