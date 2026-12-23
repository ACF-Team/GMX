#include "editor/text.h"

#include <cstring>
#include <format>

namespace gmx::editor
{
	namespace
	{
		bool Plain(std::string_view word)
		{
			for (unsigned char c : word)
			{
				if (c <= ' ' || c == '"' || c == '\\' || c == 0x7F)
					return false;
			}
			return !word.empty();
		}
	}

	void TextWriter::Put(std::string_view word, bool quoted)
	{
		if (!quoted && Plain(word))
		{
			text_ += word;
			return;
		}
		text_ += '"';
		for (char c : word)
		{
			switch (c)
			{
			case '"': text_ += "\\\""; break;
			case '\\': text_ += "\\\\"; break;
			case '\n': text_ += "\\n"; break;
			case '\r': text_ += "\\r"; break;
			case '\t': text_ += "\\t"; break;
			default: text_ += c;
			}
		}
		text_ += '"';
	}

	void TextReader::Start()
	{
		for (;;)
		{
			if (at_ == end_)
			{
				done_ = true;
				word_ = lineEnd_ = end_;
				return;
			}
			++line_;
			auto* newline = static_cast<const char*>(std::memchr(at_, '\n', static_cast<std::size_t>(end_ - at_)));
			lineEnd_ = newline ? newline : end_;
			auto* next = newline ? newline + 1 : end_;
			// a checkout can put these in
			if (lineEnd_ != at_ && lineEnd_[-1] == '\r')
				--lineEnd_;
			word_ = at_;
			while (word_ != lineEnd_ && *word_ == '\t')
				++word_;
			depth_ = static_cast<std::size_t>(word_ - at_);
			at_ = next;
			SkipSpaces();
			if (word_ != lineEnd_)
				break;
		}
		if (depth_ == 0 && lineEnd_ - word_ >= 7 && (!std::memcmp(word_, "<<<<<<<", 7) || !std::memcmp(word_, "=======", 7) || !std::memcmp(word_, ">>>>>>>", 7)))
			Fail("an unfinished merge");
	}

	std::string_view TextReader::Word()
	{
		if (!More())
			Fail("something is missing");
		quoted_ = *word_ == '"';
		if (!quoted_)
		{
			auto* first = word_;
			auto* space = static_cast<const char*>(std::memchr(word_, ' ', static_cast<std::size_t>(lineEnd_ - word_)));
			word_ = space ? space : lineEnd_;
			std::string_view word(first, static_cast<std::size_t>(word_ - first));
			SkipSpaces();
			return word;
		}
		auto* first = ++word_;
		bool escaped = false;
		while (word_ != lineEnd_ && *word_ != '"')
		{
			if (*word_ == '\\')
			{
				escaped = true;
				if (++word_ == lineEnd_)
					break;
			}
			++word_;
		}
		if (word_ == lineEnd_)
			Fail("a quote isn't closed");
		std::string_view word(first, static_cast<std::size_t>(word_ - first));
		++word_;
		SkipSpaces();
		if (!escaped)
			return word;
		unescaped_.clear();
		for (std::size_t i = 0; i < word.size(); ++i)
		{
			if (word[i] != '\\')
			{
				unescaped_ += word[i];
				continue;
			}
			switch (word[++i])
			{
			case 'n': unescaped_ += '\n'; break;
			case 'r': unescaped_ += '\r'; break;
			case 't': unescaped_ += '\t'; break;
			default: unescaped_ += word[i];
			}
		}
		return unescaped_;
	}

	void TextReader::Next()
	{
		if (More())
			Fail("too much on the line");
		Start();
	}

	void TextReader::Skip()
	{
		auto depth = depth_;
		do
			Start();
		while (!done_ && depth_ > depth);
	}

	void TextReader::Fail(std::string_view what) const
	{
		// 0 for a file with nothing in it
		throw TextError(line_ ? std::format("line {}: {}", line_, what) : std::string(what));
	}
}
