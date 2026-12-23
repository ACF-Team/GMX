#pragma once

#include "editor_qt/logic/operation.h"

#include <limits>
#include <string>
#include <utility>
#include <vector>

// Rows for an operation's settings. The values are the operation's own, which has to stay as long as the rows do

namespace gmx::editor
{
	inline PropertyRow NumberSetting(std::string label, double& value, double min, double max, double step, Operation::Changed changed, std::string unit = {})
	{
		Property number;
		number.kind = Property::Kind::Number;
		number.value = value;
		number.min = min;
		number.max = max;
		number.step = step;
		number.unit = std::move(unit);
		number.atRight = true;
		number.set = [&value, changed = std::move(changed)](const Value& to, bool again) {
			value = std::get<double>(to);
			changed(again);
		};
		PropertyRow row;
		row.label = std::move(label);
		row.fields.push_back(std::move(number));
		return row;
	}

	inline PropertyRow NumberSetting(std::string label, int& value, int min, int max, Operation::Changed changed)
	{
		Property number;
		number.kind = Property::Kind::Number;
		number.value = static_cast<double>(value);
		number.min = min;
		number.max = max;
		number.wholeSteps = true;
		number.decimals = 0;
		number.atRight = true;
		number.set = [&value, changed = std::move(changed)](const Value& to, bool again) {
			value = static_cast<int>(std::get<double>(to));
			changed(again);
		};
		PropertyRow row;
		row.label = std::move(label);
		row.fields.push_back(std::move(number));
		return row;
	}

	inline PropertyRow CheckSetting(std::string label, bool& value, Operation::Changed changed)
	{
		Property check;
		check.kind = Property::Kind::Check;
		check.value = value;
		check.set = [&value, changed = std::move(changed)](const Value& to, bool) {
			value = std::get<bool>(to);
			changed(false);
		};
		PropertyRow row;
		row.label = std::move(label);
		row.fields.push_back(std::move(check));
		return row;
	}

	/// For an enum whose values go up from 0, by their names in order
	template <class Enum>
	PropertyRow ChoiceSetting(std::string label, Enum& value, const std::vector<std::string>& names, Operation::Changed changed)
	{
		Property choice;
		choice.kind = Property::Kind::Choice;
		for (const auto& name : names)
			choice.choices.push_back({name, name});
		choice.value = names[static_cast<std::size_t>(value)];
		choice.set = [&value, names, changed = std::move(changed)](const Value& to, bool) {
			for (std::size_t i = 0; i < names.size(); ++i)
			{
				if (names[i] == std::get<std::string>(to))
					value = static_cast<Enum>(i);
			}
			changed(false);
		};
		PropertyRow row;
		row.label = std::move(label);
		row.fields.push_back(std::move(choice));
		return row;
	}
}
