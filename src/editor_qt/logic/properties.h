#pragma once

#include <functional>
#include <limits>
#include <string>
#include <variant>
#include <vector>

namespace gmx::editor
{
	/// A check's bool, a number's double, everything else's text
	using Value = std::variant<std::string, double, bool>;

	struct Choice
	{
		std::string value;
		std::string text;
	};

	/// A setting as a panel shows it
	struct Property
	{
		enum class Kind
		{
			Number,
			Text,
			Check,
			/// A drop-down of its choices
			Choice,
			/// Its choices beside each other
			Buttons,
			/// "255 255 255"
			Color,
			/// Runs set
			Button,
		};

		Kind kind = Kind::Text;
		/// Shown inside a stacked number and on a button
		std::string name;
		Value value;
		double min = -std::numeric_limits<double>::infinity();
		double max = std::numeric_limits<double>::infinity();
		/// What dragging ten pixels changes
		double step = 1.0;
		/// A drag moves it by whole steps
		bool wholeSteps = false;
		int decimals = 4;
		std::string unit;
		std::vector<Choice> choices;
		/// At its right end
		std::string icon;
		/// A number at the right end of its field
		bool atRight = false;
		/// A drag only sets it once it's let go of
		bool atEnd = false;
		/// Null for one that can't be changed. again is true while the same drag goes on
		std::function<void(const Value& value, bool again)> set;

		double Number() const { return std::get<double>(value); }
	};

	struct PropertyRow
	{
		enum class Form
		{
			/// The label at the left, the fields beside each other
			Labelled,
			/// The label above, the fields under each other
			Stack,
			/// No label, the fields across the panel
			Wide,
			/// Lines of text in columns, one of them picked
			List,
		};

		Form form = Form::Labelled;
		std::string label;
		std::vector<Property> fields;
		std::vector<std::vector<std::string>> lines;
		/// Before each line. Empty for none
		std::vector<std::string> icons;
		int picked = -1;
		std::function<void(int line)> pick;
		/// For lines with a picture before them
		bool pictures = false;
	};

	struct PropertyPanel
	{
		std::string name;
		std::vector<PropertyRow> rows;
		bool open = true;
		/// For a panel with a plus. Null for none
		std::function<void()> add;
		/// Makes the rows when it's open, for ones that take a while. Null for none
		std::function<std::vector<PropertyRow>()> fill;
	};
	using PropertyPanels = std::vector<PropertyPanel>;

	/// Whether both are drawn with the same fields, whatever's in them
	bool SameFields(const PropertyPanels& a, const PropertyPanels& b);
	/// Only the rows whose label or panel has text in it
	PropertyPanels Search(PropertyPanels panels, std::string_view text);
	/// In lower case, ASCII only
	bool HasText(std::string_view in, std::string_view lowered);
	std::string Lowered(std::string_view text);
}
