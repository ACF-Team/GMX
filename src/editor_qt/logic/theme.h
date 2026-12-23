#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace gmx::editor
{
	/// The window's colours, by the names a theme file has them under
	enum class Color
	{
		Window,
		Panel,
		Header,
		Section,
		Field,
		FieldHover,
		Line,
		Text,
		Label,
		Dim,
		Button,
		ButtonHover,
		Selected,
		SelectedText,
		SelectedDim,
		Slider,
		Check,
		Tabs,
		TabText,
		Rows,
		Folder,
		Overlay,
		ViewHeader,
		ViewBack,
		ViewLine,
		ViewLineFine,
		ViewObject,
		ViewSolid,
		ViewSelected,
		ViewTrigger,
		ViewText,
		AxisX,
		AxisY,
		AxisZ,
		AxisBack,
		Tip,
		TipText,
		TipKey,
		Count,
	};

	struct Rgba
	{
		std::uint8_t r = 0;
		std::uint8_t g = 0;
		std::uint8_t b = 0;
		std::uint8_t a = 255;

		/// "#rrggbb" or "#rrggbbaa"
		static std::optional<Rgba> Parse(std::string_view text);
		bool operator==(const Rgba&) const = default;
	};

	struct Theme
	{
		std::string name;
		bool dark = false;
		std::array<Rgba, static_cast<std::size_t>(Color::Count)> colors{};

		const Rgba& operator[](Color color) const { return colors[static_cast<std::size_t>(color)]; }

		static std::string_view NameOf(Color color);
		/// "name" and "dark" lines, then a colour a line. Nothing when one can't be read, or is missing and rest hasn't a theme
		/// as light or dark to take it from
		static std::optional<Theme> Parse(std::string_view text, std::span<const Theme> rest = {});
	};
}
