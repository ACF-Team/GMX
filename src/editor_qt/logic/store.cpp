#include "editor_qt/logic/store.h"

#include "editor_qt/logic/numbers.h"

#include <algorithm>

namespace gmx::editor
{
	std::string Store::Get(std::string_view name, std::string_view fallback) const
	{
		auto value = values_.find(name);
		return value != values_.end() ? value->second : std::string(fallback);
	}

	double Store::Number(std::string_view name, double fallback) const
	{
		return ParseNumber(Get(name)).value_or(fallback);
	}

	bool Store::Is(std::string_view name, bool fallback) const
	{
		return Get(name, fallback ? "1" : "0") == "1";
	}

	void Store::Set(std::string_view name, std::string_view value)
	{
		values_.insert_or_assign(std::string(name), std::string(value));
	}

	void Store::Set(std::string_view name, double value)
	{
		Set(name, NumberText(value, 9));
	}

	void Store::Remove(std::string_view name)
	{
		if (auto value = values_.find(name); value != values_.end())
			values_.erase(value);
	}

	std::string Store::Text() const
	{
		std::string text;
		for (const auto& [name, value] : values_)
		{
			text += name + " ";
			for (char c : value)
			{
				if (c == '\\' || c == '\n')
					text += '\\';
				text += c == '\n' ? 'n' : c;
			}
			text += '\n';
		}
		return text;
	}

	Store Store::Parse(std::string_view text)
	{
		Store store;
		while (!text.empty())
		{
			auto line = text.substr(0, text.find('\n'));
			text.remove_prefix(std::min(text.size(), line.size() + 1));
			if (line.ends_with('\r'))
				line.remove_suffix(1);
			const auto space = line.find(' ');
			if (space == line.npos || space == 0)
				continue;
			std::string value;
			for (std::size_t i = space + 1; i < line.size(); ++i)
			{
				if (line[i] == '\\' && i + 1 < line.size())
					value += line[++i] == 'n' ? '\n' : line[i];
				else
					value += line[i];
			}
			store.Set(line.substr(0, space), value);
		}
		return store;
	}
}
