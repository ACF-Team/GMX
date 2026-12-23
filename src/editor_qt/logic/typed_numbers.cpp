#include "editor_qt/logic/typed_numbers.h"

#include "editor_qt/logic/numbers.h"

#include <algorithm>

namespace gmx::editor
{
	bool TypedNumbers::Take(const Key& key)
	{
		if (key.ctrl || key.alt)
			return false;
		auto& one = numbers_[at_];
		std::string name = key.name;
		if (name.starts_with("Numpad ") && name.size() == 8)
			name = name.substr(7);
		if (name == "-" || name == "Minus")
			one.negative = !one.negative;
		else if (name.size() == 1 && ((name[0] >= '0' && name[0] <= '9') || name[0] == '.' || (name[0] == '/' && !one.text.empty())))
			one.text += name;
		else if (name == "Backspace" && Any())
		{
			if (one.text.empty())
				one.negative = false;
			else
				one.text.pop_back();
		}
		else if (name == "Tab" && count_ > 1)
			at_ = (at_ + (key.shift ? count_ - 1 : 1)) % count_;
		else
			return false;
		return true;
	}

	bool TypedNumbers::Any() const
	{
		return std::ranges::any_of(numbers_, [](const One& one) { return one.negative || !one.text.empty(); });
	}

	std::optional<double> TypedNumbers::operator[](std::size_t i) const
	{
		const auto& one = numbers_[i];
		if (one.text.empty())
			return std::nullopt;
		auto text = one.text;
		while (!text.empty() && text.back() == '/')
			text.pop_back();
		const auto number = Evaluate(text);
		return number ? std::optional(one.negative ? -*number : *number) : std::nullopt;
	}

	std::string TypedNumbers::Text(std::size_t i) const
	{
		const auto& one = numbers_[i];
		if (one.text.empty() && !one.negative && (i != at_ || !Any()))
			return {};
		return (one.negative ? "-" : "") + one.text + (i == at_ ? "|" : "");
	}

	void TypedNumbers::SetCount(std::size_t count)
	{
		count_ = std::min(count, numbers_.size());
		at_ = std::min(at_, count_ - 1);
	}
}
