#include "editor_qt/logic/keys.h"

namespace gmx::editor
{
	std::optional<Key> Key::Parse(std::string_view text)
	{
		Key key;
		auto take = [&](std::string_view word, bool& held) {
			if (held || !text.starts_with(word) || text.size() <= word.size() || text[word.size()] != ' ')
				return false;
			held = true;
			text.remove_prefix(word.size() + 1);
			return true;
		};
		while (take("Ctrl", key.ctrl) || take("Shift", key.shift) || take("Alt", key.alt))
			;
		if (text.empty() || text.front() == ' ' || text.back() == ' ')
			return std::nullopt;
		key.name = text;
		return key;
	}

	std::string Key::Text() const
	{
		std::string text;
		if (ctrl)
			text += "Ctrl ";
		if (shift)
			text += "Shift ";
		if (alt)
			text += "Alt ";
		return text + name;
	}

	Keys ParseKeys(std::string_view text)
	{
		Keys keys;
		while (!text.empty())
		{
			auto end = text.find(", ");
			if (auto key = Key::Parse(text.substr(0, end)))
				keys.push_back(*key);
			if (end == text.npos)
				break;
			text.remove_prefix(end + 2);
		}
		return keys;
	}

	std::string KeysText(const Keys& keys)
	{
		std::string text;
		for (const auto& key : keys)
			text += (text.empty() ? "" : ", ") + key.Text();
		return text;
	}
}
