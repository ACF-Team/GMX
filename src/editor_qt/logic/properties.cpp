#include "editor_qt/logic/properties.h"

#include <algorithm>

namespace gmx::editor
{
	namespace
	{
		char Lower(char c)
		{
			return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
		}

		bool SameChoices(const Property& a, const Property& b)
		{
			return std::ranges::equal(a.choices, b.choices, [](const Choice& x, const Choice& y) { return x.value == y.value && x.text == y.text; });
		}

		bool Same(const PropertyRow& a, const PropertyRow& b)
		{
			return a.form == b.form && a.label == b.label && a.lines.size() == b.lines.size() &&
				std::ranges::equal(a.fields, b.fields, [](const Property& x, const Property& y) {
					return x.kind == y.kind && x.name == y.name && x.icon == y.icon && SameChoices(x, y);
				});
		}
	}

	bool SameFields(const PropertyPanels& a, const PropertyPanels& b)
	{
		return std::ranges::equal(a, b, [](const PropertyPanel& x, const PropertyPanel& y) {
			return x.name == y.name && !x.add == !y.add && !x.remove == !y.remove && std::ranges::equal(x.rows, y.rows, Same);
		});
	}

	std::string Lowered(std::string_view text)
	{
		std::string lowered(text);
		std::ranges::transform(lowered, lowered.begin(), Lower);
		return lowered;
	}

	bool HasText(std::string_view in, std::string_view lowered)
	{
		if (lowered.empty())
			return true;
		if (in.size() < lowered.size())
			return false;
		const char first = lowered.front();
		for (std::size_t i = 0; i + lowered.size() <= in.size(); ++i)
		{
			if (Lower(in[i]) == first && std::equal(lowered.begin() + 1, lowered.end(), in.begin() + static_cast<std::ptrdiff_t>(i) + 1,
					[](char a, char b) { return a == Lower(b); }))
				return true;
		}
		return false;
	}

	SearchWords::SearchWords(std::string_view typed)
	{
		const auto lowered = Lowered(typed);
		for (std::size_t at = 0; at < lowered.size();)
		{
			const auto end = std::min(lowered.find(' ', at), lowered.size());
			if (end > at)
				words_.push_back(lowered.substr(at, end - at));
			at = end + 1;
		}
	}

	bool SearchWords::In(std::string_view text) const
	{
		return std::ranges::all_of(words_, [&](const std::string& word) { return HasText(text, word); });
	}

	PropertyPanels Search(PropertyPanels panels, std::string_view text)
	{
		if (text.empty())
			return panels;
		auto lowered = Lowered(text);
		for (auto& panel : panels)
		{
			if (!HasText(panel.name, lowered))
				std::erase_if(panel.rows, [&](const PropertyRow& row) { return !HasText(row.label, lowered); });
			panel.open = true;
		}
		std::erase_if(panels, [](const PropertyPanel& panel) { return panel.rows.empty(); });
		return panels;
	}
}
