#pragma once

#include <functional>
#include <limits>
#include <optional>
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
			/// Its points as a curve
			Graph,
		};

		Kind kind = Kind::Text;
		/// Shown inside a stacked number and on a button, and the tooltip of a check with an icon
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
		/// Others can be typed in
		bool typed = false;
		/// At its right end. A check with one is a button of it, a letter for its text
		std::string icon;
		/// Clicking the icon picks from one of the browser's libraries: what's marked in it and what one that's picked is
		/// here. None for a plain icon
		std::optional<std::size_t> library = {};
		std::string item = {};
		std::function<std::string(const std::string& item)> valueOf = {};
		/// A number at the right end of its field
		bool atRight = false;
		/// A number's field is filled up to it from min to max, by this power of how far it's filled. 0 for no filling
		double slider = 0.0;
		/// From 0 to 1, left to right
		std::vector<double> points;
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
		/// An eye at each line's right end, open or not. Empty for none
		std::vector<bool> eyes;
		std::function<void(int line)> look;
		/// A line dragged to another's place. Null for ones that stay
		std::function<void(int line, int to)> move;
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
		/// For one with a minus beside its plus
		std::function<void()> remove = {};
	};
	using PropertyPanels = std::vector<PropertyPanel>;

	/// Whether both are drawn with the same fields, whatever's in them
	bool SameFields(const PropertyPanels& a, const PropertyPanels& b);
	/// Only the rows whose label or panel has text in it
	PropertyPanels Search(PropertyPanels panels, std::string_view text);
	/// In lower case, ASCII only
	bool HasText(std::string_view in, std::string_view lowered);
	std::string Lowered(std::string_view text);

	/// What's typed in a search: every word of it has to be there, in any order
	class SearchWords
	{
	public:
		explicit SearchWords(std::string_view typed);
		bool None() const { return words_.empty(); }
		bool In(std::string_view text) const;

	private:
		std::vector<std::string> words_;
	};
}
