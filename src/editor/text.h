#pragma once

#include <charconv>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>

// The text maps are kept in. A line is words between spaces, and lines with one more tab belong to the line over them.
// A word with a space, a quote or nothing in it goes in quotes

namespace gmx::editor
{
	class TextWriter
	{
	public:
		/// Starts a line
		void Line(std::string_view word)
		{
			End();
			text_.append(depth_, '\t');
			Put(word, false);
			open_ = true;
		}
		/// Starts one whose first word is only a value: in quotes, whatever it is
		void LineOf(std::string_view word)
		{
			End();
			text_.append(depth_, '\t');
			Put(word, true);
			open_ = true;
		}
		/// Starts one of numbers
		template <class T>
			requires std::integral<T> || std::floating_point<T>
		void LineOf(T value)
		{
			End();
			text_.append(depth_, '\t');
			PutNumber(value);
			open_ = true;
		}

		TextWriter& Word(std::string_view word)
		{
			text_ += ' ';
			Put(word, false);
			return *this;
		}
		/// Read back as the very same value
		template <class T>
			requires std::integral<T> || std::floating_point<T>
		TextWriter& Number(T value)
		{
			text_ += ' ';
			PutNumber(value);
			return *this;
		}

		void In() { ++depth_; }
		void Out() { --depth_; }

		std::string Take()
		{
			End();
			return std::move(text_);
		}
		std::string_view View()
		{
			End();
			return text_;
		}
		/// To start over in the memory it has
		void Clear()
		{
			text_.clear();
			depth_ = 0;
			open_ = false;
		}
		/// Lines written before, at any depth of their own
		void Append(std::string_view lines)
		{
			End();
			text_ += lines;
		}
		std::size_t Size() const { return text_.size(); }

	private:
		void End()
		{
			if (open_)
				text_ += '\n';
			open_ = false;
		}
		void Put(std::string_view word, bool quoted);
		template <class T>
		void PutNumber(T value)
		{
			char digits[32];
			std::to_chars_result result;
			if constexpr (std::same_as<T, bool>)
				result = std::to_chars(digits, digits + sizeof(digits), static_cast<int>(value));
			else
				result = std::to_chars(digits, digits + sizeof(digits), value);
			text_.append(digits, result.ptr);
		}

		std::string text_;
		std::size_t depth_ = 0;
		bool open_ = false;
	};

	/// Throws one of these, with the line it's in
	struct TextError : std::runtime_error
	{
		using std::runtime_error::runtime_error;
	};

	class TextReader
	{
	public:
		/// text has to outlive the reader and what it gives
		explicit TextReader(std::string_view text) : at_(text.data()), end_(text.data() + text.size()) { Start(); }

		/// Whether there's a line at this depth here, not one further out or the end
		bool At(std::size_t depth) const { return !done_ && depth_ == depth; }
		bool Done() const { return done_; }
		std::size_t Depth() const { return depth_; }

		/// Whether the line has another word
		bool More() const { return word_ != lineEnd_; }
		/// Whether the line's next word starts with c
		bool Starts(char c) const { return More() && *word_ == c; }
		/// The line's next word. The last one read is gone when it had something escaped in it
		std::string_view Word();
		/// Whether the last one was in quotes
		bool Quoted() const { return quoted_; }
		template <class T>
			requires std::integral<T> || std::floating_point<T>
		T Number()
		{
			if (!More())
				Fail("a number is missing");
			T value{};
			std::from_chars_result result;
			if constexpr (std::same_as<T, bool>)
			{
				int read = 0;
				result = std::from_chars(word_, lineEnd_, read);
				value = read != 0;
			}
			else if constexpr (std::floating_point<T>)
				result = ReadFloat(word_, lineEnd_, value);
			else
				result = std::from_chars(word_, lineEnd_, value);
			if (result.ec != std::errc() || (result.ptr != lineEnd_ && *result.ptr != ' '))
				Fail("not a number");
			word_ = result.ptr;
			SkipSpaces();
			return value;
		}

		/// To the next line. Fails when this one has words left
		void Next();
		/// Past this line and all that belongs to it
		void Skip();

		[[noreturn]] void Fail(std::string_view what) const;

	private:
		/// std::from_chars, quicker for the numbers maps are full of
		template <class T>
		static std::from_chars_result ReadFloat(const char* first, const char* last, T& value)
		{
			// up to 15 digits and a power of ten a double has exactly: one rounding, the right one
			static constexpr double Powers[] = {1e0, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11, 1e12, 1e13, 1e14, 1e15};
			const char* at = first;
			const bool minus = at != last && *at == '-';
			at += minus;
			std::uint64_t digits = 0;
			int count = 0, after = 0;
			for (; at != last && static_cast<unsigned>(*at - '0') < 10; ++at, ++count)
				digits = digits * 10 + static_cast<unsigned>(*at - '0');
			if (count && count <= 15 && at != last && *at == '.')
			{
				for (++at; at != last && static_cast<unsigned>(*at - '0') < 10 && count <= 15; ++at, ++count, ++after)
					digits = digits * 10 + static_cast<unsigned>(*at - '0');
			}
			if (count == 0 || count > 15 || (at != last && *at != ' '))
				return std::from_chars(first, last, value);
			const double number = static_cast<double>(digits) / Powers[after];
			// a float rounded from a double already rounded can be off
			if constexpr (std::same_as<T, float>)
			{
				if (after && count > 7)
					return std::from_chars(first, last, value);
				value = after ? static_cast<float>(digits) / static_cast<float>(Powers[after]) : static_cast<float>(digits);
				if (after > 10)
					return std::from_chars(first, last, value);
				if (minus)
					value = -value;
			}
			else
				value = minus ? -number : number;
			return {at, std::errc()};
		}

		void Start();
		void SkipSpaces()
		{
			while (word_ != lineEnd_ && *word_ == ' ')
				++word_;
		}

		const char* at_;
		const char* end_;
		const char* word_ = nullptr;
		const char* lineEnd_ = nullptr;
		std::size_t depth_ = 0;
		std::size_t line_ = 0;
		bool done_ = false;
		bool quoted_ = false;
		std::string unescaped_;
	};
}
