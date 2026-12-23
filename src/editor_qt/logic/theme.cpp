#include "editor_qt/logic/theme.h"

#include <algorithm>

namespace gmx::editor
{
	namespace
	{
		constexpr std::array<std::string_view, static_cast<std::size_t>(Color::Count)> Names{
			"window", "panel", "header", "section", "field", "field_hover", "line", "text", "label", "dim", "button", "button_hover", "selected",
			"selected_text", "selected_dim", "slider", "check", "tabs", "tab_text", "rows", "folder", "overlay", "view_header", "view_back",
			"view_line", "view_line_fine", "view_object", "view_solid", "view_selected", "view_trigger", "view_text", "axis_x", "axis_y", "axis_z", "axis_back", "tip",
			"tip_text", "tip_key",
		};
		static_assert(!Names.back().empty());

		int Digit(char c)
		{
			return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
		}
	}

	std::optional<Rgba> Rgba::Parse(std::string_view text)
	{
		if ((text.size() != 7 && text.size() != 9) || text.front() != '#')
			return std::nullopt;
		std::uint8_t parts[4]{0, 0, 0, 255};
		for (std::size_t i = 0; i * 2 + 1 < text.size(); ++i)
		{
			const int high = Digit(text[i * 2 + 1]), low = Digit(text[i * 2 + 2]);
			if (high < 0 || low < 0)
				return std::nullopt;
			parts[i] = static_cast<std::uint8_t>(high * 16 + low);
		}
		return Rgba{parts[0], parts[1], parts[2], parts[3]};
	}

	std::string_view Theme::NameOf(Color color)
	{
		return Names[static_cast<std::size_t>(color)];
	}

	std::optional<Theme> Theme::Parse(std::string_view text, std::span<const Theme> rest)
	{
		Theme theme;
		std::array<bool, Names.size()> has{};
		while (!text.empty())
		{
			auto line = text.substr(0, text.find('\n'));
			text.remove_prefix(std::min(text.size(), line.size() + 1));
			while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
				line.remove_suffix(1);
			const auto space = line.find(' ');
			if (line.empty() || line.starts_with("//"))
				continue;
			if (space == line.npos)
				return std::nullopt;
			const auto name = line.substr(0, space), value = line.substr(space + 1);
			if (name == "name")
				theme.name = value;
			else if (name == "dark")
				theme.dark = value == "1";
			else
			{
				const auto place = static_cast<std::size_t>(std::ranges::find(Names, name) - Names.begin());
				const auto color = Rgba::Parse(value);
				if (place == Names.size() || !color)
					return std::nullopt;
				theme.colors[place] = *color;
				has[place] = true;
			}
		}
		if (theme.name.empty())
			return std::nullopt;
		const auto like = std::ranges::find(rest, theme.dark, &Theme::dark);
		for (std::size_t i = 0; i < has.size(); ++i)
		{
			if (!has[i] && like == rest.end())
				return std::nullopt;
			if (!has[i])
				theme.colors[i] = like->colors[i];
		}
		return theme;
	}
}
