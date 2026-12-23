#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace gmx::editor
{
	/// What was typed in a number field: a number or arithmetic with + - * / ^ brackets, pi, sqrt, sin, cos, tan and abs, in
	/// degrees. Nothing for anything else
	std::optional<double> Evaluate(std::string_view text);

	/// With no more decimals than it needs
	std::string NumberText(double value, int decimals = 4);

	/// The whole text as a number, whatever the system's decimal point is
	std::optional<double> ParseNumber(std::string_view text);
}
