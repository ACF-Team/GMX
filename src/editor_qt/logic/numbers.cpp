#include "editor_qt/logic/numbers.h"

#include <charconv>
#include <cmath>
#include <numbers>

namespace gmx::editor
{
	namespace
	{
		class Reader
		{
		public:
			explicit Reader(std::string_view text) : text_(text) {}

			std::optional<double> All()
			{
				auto value = Sum();
				Skip();
				if (!text_.empty() || !value || !std::isfinite(*value))
					return std::nullopt;
				return value;
			}

		private:
			void Skip()
			{
				while (!text_.empty() && (text_.front() == ' ' || text_.front() == '\t'))
					text_.remove_prefix(1);
			}

			bool Take(std::string_view what)
			{
				Skip();
				if (!text_.starts_with(what))
					return false;
				text_.remove_prefix(what.size());
				return true;
			}

			std::optional<double> Sum()
			{
				auto value = Product();
				while (value)
				{
					bool minus = false;
					if (!Take("+") && !(minus = Take("-")))
						break;
					auto other = Product();
					if (!other)
						return std::nullopt;
					*value += minus ? -*other : *other;
				}
				return value;
			}

			std::optional<double> Product()
			{
				auto value = Signed();
				while (value)
				{
					bool divide = false;
					if (!Take("*") && !(divide = Take("/")))
						break;
					auto other = Signed();
					if (!other)
						return std::nullopt;
					*value = divide ? *value / *other : *value * *other;
				}
				return value;
			}

			std::optional<double> Signed()
			{
				if (++depth_ > 100)
					return std::nullopt;
				std::optional<double> value;
				if (Take("-"))
				{
					value = Signed();
					if (value)
						value = -*value;
				}
				else if (Take("+"))
					value = Signed();
				else
					value = Power();
				--depth_;
				return value;
			}

			std::optional<double> Power()
			{
				auto value = Single();
				if (value && (Take("^") || Take("**")))
				{
					auto other = Signed();
					if (!other)
						return std::nullopt;
					return std::pow(*value, *other);
				}
				return value;
			}

			std::optional<double> Single()
			{
				constexpr double toRadians = std::numbers::pi / 180.0;
				if (Take("("))
				{
					auto value = Sum();
					return value && Take(")") ? value : std::nullopt;
				}
				if (Take("pi"))
					return std::numbers::pi;
				if (Take("sqrt"))
					return Of([](double x) { return std::sqrt(x); });
				if (Take("sin"))
					return Of([](double x) { return std::sin(x * toRadians); });
				if (Take("cos"))
					return Of([](double x) { return std::cos(x * toRadians); });
				if (Take("tan"))
					return Of([](double x) { return std::tan(x * toRadians); });
				if (Take("abs"))
					return Of([](double x) { return std::abs(x); });

				Skip();
				double value = 0.0;
				auto [end, error] = std::from_chars(text_.data(), text_.data() + text_.size(), value);
				if (error != std::errc())
					return std::nullopt;
				text_.remove_prefix(static_cast<std::size_t>(end - text_.data()));
				Take("\u00b0");
				return value;
			}

			template <class Fn>
			std::optional<double> Of(Fn fn)
			{
				if (!Take("("))
					return std::nullopt;
				auto value = Sum();
				return value && Take(")") ? std::optional(fn(*value)) : std::nullopt;
			}

			std::string_view text_;
			int depth_ = 0;
		};
	}

	std::optional<double> Evaluate(std::string_view text)
	{
		return Reader(text).All();
	}

	std::string NumberText(double value, int decimals)
	{
		char text[400];
		auto [end, error] = std::to_chars(text, text + sizeof(text), value, std::chars_format::fixed, decimals);
		if (error != std::errc())
			return "0";
		std::string_view shown(text, end);
		if (shown.find('.') != shown.npos)
		{
			while (shown.back() == '0')
				shown.remove_suffix(1);
			if (shown.back() == '.')
				shown.remove_suffix(1);
		}
		return shown == "-0" ? "0" : std::string(shown);
	}

	std::optional<double> ParseNumber(std::string_view text)
	{
		double value = 0.0;
		auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
		if (error != std::errc() || end != text.data() + text.size() || !std::isfinite(value))
			return std::nullopt;
		return value;
	}
}
