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

	std::vector<std::string> Store::Under(std::string_view start) const
	{
		std::vector<std::string> names;
		for (auto value = values_.lower_bound(start); value != values_.end() && value->first.starts_with(start); ++value)
			names.push_back(value->first.substr(start.size()));
		return names;
	}

	std::string Store::Text() const
	{
		std::string text;
		// the first space is where the value starts
		const auto write = [&](const std::string& from, bool isName) {
			for (char c : from)
			{
				const bool space = isName && c == ' ';
				if (c == '\\' || c == '\n' || space)
					text += '\\';
				text += c == '\n' ? 'n' : space ? 's' : c;
			}
		};
		for (const auto& [name, value] : values_)
		{
			write(name, true);
			text += ' ';
			write(value, false);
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
			const auto read = [](std::string_view from) {
				std::string to;
				for (std::size_t i = 0; i < from.size(); ++i)
				{
					if (from[i] == '\\' && i + 1 < from.size())
						to += from[++i] == 'n' ? '\n' : from[i] == 's' ? ' ' : from[i];
					else
						to += from[i];
				}
				return to;
			};
			store.Set(read(line.substr(0, space)), read(line.substr(space + 1)));
		}
		return store;
	}
}
