#include "editor/import_text.h"

#include <charconv>
#include <cmath>
#include <limits>

namespace gmx::editor::vmf
{
	namespace
	{
		constexpr bool IsSpace(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\0'; }

		class Reader
		{
		public:
			explicit Reader(std::string_view text) : at_(text.data()), end_(text.data() + text.size()) {}

			std::expected<Items, std::string> Read()
			{
				Items items;
				std::vector<std::uint32_t> open;
				std::string_view name;
				std::string_view value;
				for (;;)
				{
					auto token = Next(name);
					if (token == Token::Failed)
						return Fail(error_);
					if (token == Token::End)
						break;
					if (token == Token::Open)
						return Fail("a { without a name");
					if (token == Token::Close)
					{
						if (open.empty())
							return Fail("a } too many");
						items[open.back()].end = static_cast<std::uint32_t>(items.size());
						open.pop_back();
						continue;
					}
					if (items.size() >= std::numeric_limits<std::uint32_t>::max() - 1)
						return Fail("too much in one file");
					token = Next(value);
					if (token == Token::Failed)
						return Fail(error_);
					if (token == Token::Text)
						items.push_back({name, value});
					else if (token == Token::Open)
					{
						if (open.size() >= MostDepth)
							return Fail("too many chunks in each other");
						open.push_back(static_cast<std::uint32_t>(items.size()));
						items.push_back({name, {}});
					}
					else
						return Fail("\"" + std::string(name.substr(0, 64)) + "\" has no value");
				}
				if (!open.empty())
					return Fail("the file ends inside \"" + std::string(items[open.back()].name.substr(0, 64)) + "\"");
				return items;
			}

		private:
			enum class Token
			{
				Text,
				Open,
				Close,
				End,
				Failed,
			};

			Token Next(std::string_view& text)
			{
				for (;;)
				{
					while (at_ < end_ && IsSpace(*at_))
						line_ += *at_++ == '\n';
					if (end_ - at_ < 2 || at_[0] != '/' || at_[1] != '/')
						break;
					while (at_ < end_ && *at_ != '\n')
						++at_;
				}
				if (at_ == end_)
					return Token::End;
				if (*at_ == '{')
					return ++at_, Token::Open;
				if (*at_ == '}')
					return ++at_, Token::Close;
				if (*at_ == '"')
				{
					const auto* first = ++at_;
					while (at_ < end_ && *at_ != '"' && *at_ != '\n')
						++at_;
					if (at_ == end_ || *at_ != '"')
					{
						error_ = "a \" is never closed";
						return Token::Failed;
					}
					text = {first, at_++};
					return Token::Text;
				}
				const auto* first = at_;
				while (at_ < end_ && !IsSpace(*at_) && *at_ != '{' && *at_ != '}' && *at_ != '"')
					++at_;
				text = {first, at_};
				return Token::Text;
			}

			std::unexpected<std::string> Fail(const std::string& why) const { return std::unexpected("line " + std::to_string(line_) + ": " + why); }

			const char* at_;
			const char* end_;
			std::size_t line_ = 1;
			const char* error_ = "";
		};

		constexpr char Lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; }

		constexpr bool Between(char c) { return IsSpace(c) || c == '[' || c == ']' || c == '(' || c == ')'; }

		// Where it stopped
		const char* ReadNumbers(std::string_view text, std::span<double> out, std::size_t& count)
		{
			const auto* at = text.data();
			const auto* end = at + text.size();
			for (count = 0; count < out.size(); ++count)
			{
				while (at < end && Between(*at))
					++at;
				if (at + 1 < end && *at == '+' && at[1] != '-')
					++at;
				const auto [next, error] = std::from_chars(at, end, out[count]);
				if (error != std::errc() || !std::isfinite(out[count]))
					break;
				at = next;
			}
			return at;
		}
	}

	std::expected<Items, std::string> Read(std::string_view text)
	{
		if (text.starts_with("\xEF\xBB\xBF"))
			text.remove_prefix(3);
		return Reader(text).Read();
	}

	bool Same(std::string_view a, std::string_view b)
	{
		if (a.size() != b.size())
			return false;
		for (std::size_t i = 0; i < a.size(); ++i)
		{
			if (Lower(a[i]) != Lower(b[i]))
				return false;
		}
		return true;
	}

	std::size_t Numbers(std::string_view text, std::span<double> out)
	{
		std::size_t count = 0;
		ReadNumbers(text, out, count);
		return count;
	}

	bool OnlyNumbers(std::string_view text, std::span<double> out)
	{
		std::size_t count = 0;
		const auto* at = ReadNumbers(text, out, count);
		while (at < text.data() + text.size() && Between(*at))
			++at;
		return count == out.size() && at == text.data() + text.size();
	}

	std::int64_t Whole(std::string_view text)
	{
		while (!text.empty() && IsSpace(text.front()))
			text.remove_prefix(1);
		if (text.size() > 1 && text[0] == '+' && text[1] != '-')
			text.remove_prefix(1);
		std::int64_t value = 0;
		if (std::from_chars(text.data(), text.data() + text.size(), value).ec != std::errc())
			return 0;
		return value;
	}
}
