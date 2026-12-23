#include "editor/text.h"

#include <gtest/gtest.h>

#include <bit>
#include <cmath>
#include <limits>
#include <random>

using namespace gmx::editor;

namespace
{
	template <class T>
	T Read(const std::string& text)
	{
		TextReader reader(text);
		auto value = reader.Number<T>();
		reader.Next();
		return value;
	}

	template <class T, class Bits>
	void RoundTrip(T value)
	{
		TextWriter text;
		text.LineOf(value);
		auto line = text.Take();
		EXPECT_EQ(std::bit_cast<Bits>(Read<T>(line)), std::bit_cast<Bits>(value)) << line;
	}
}

TEST(EditorText, NumbersComeBackTheSame)
{
	std::mt19937_64 random(1);
	for (double value : {0.0, -0.0, 0.1, 1.0 / 3.0, 5e-324, 1e308, -1e22, 123456789012345.0, 1234567890123456.0, 0.000001, 1e15, 1e16, 9007199254740993.0})
		RoundTrip<double, std::uint64_t>(value);
	for (int i = 0; i < 100000; ++i)
	{
		auto any = std::bit_cast<double>(random());
		if (std::isfinite(any))
			RoundTrip<double, std::uint64_t>(any);
		RoundTrip<double, std::uint64_t>(static_cast<double>(static_cast<std::int64_t>(random() % 2000000000) - 1000000000) / 64.0);
		RoundTrip<double, std::uint64_t>(std::round(static_cast<double>(random() % 100000000)) / 1000.0);
		auto small = std::bit_cast<float>(static_cast<std::uint32_t>(random()));
		if (std::isfinite(small))
			RoundTrip<float, std::uint32_t>(small);
		RoundTrip<float, std::uint32_t>(static_cast<float>(random() % 100000) / 100.0f);
	}
}

// What people write by hand, read as the library reads it
TEST(EditorText, NumbersReadAsTheLibraryDoes)
{
	std::mt19937 random(2);
	const char symbols[] = "0123456789012345678901234567890.-e";
	for (int i = 0; i < 60000; ++i)
	{
		std::string text;
		for (int n = 1 + random() % 20; n > 0; --n)
			text += symbols[random() % (sizeof(symbols) - 1)];
		auto compare = [&]<class T>(T) {
			T right{};
			auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), right);
			const bool good = error == std::errc() && end == text.data() + text.size();
			try
			{
				EXPECT_EQ(Read<T>(text), right) << text;
				EXPECT_TRUE(good) << text;
			}
			catch (const TextError&)
			{
				EXPECT_FALSE(good) << text;
			}
		};
		compare(0.0);
		compare(0.0f);
	}
}

TEST(EditorText, WordsComeBackTheSame)
{
	std::mt19937 random(3);
	for (int i = 0; i < 20000; ++i)
	{
		std::vector<std::string> words;
		TextWriter text;
		for (int n = 1 + random() % 4; n > 0; --n)
		{
			std::string word;
			for (int k = random() % 6; k > 0; --k)
				word += "ab \"\\\n\r\t<=\xC3\x7F"[random() % 12];
			if (words.empty())
				text.LineOf(word);
			else
				text.Word(word);
			words.push_back(word);
		}
		auto line = text.Take();
		TextReader reader(line);
		for (const auto& word : words)
			EXPECT_EQ(reader.Word(), word) << line;
		EXPECT_FALSE(reader.More());
		reader.Next();
		EXPECT_TRUE(reader.Done());
	}
}

TEST(EditorText, LinesBelongToTheOnesOverThem)
{
	TextReader text("a 1\n\tb\n\t\tc\n\n\td\r\ne");
	EXPECT_TRUE(text.At(0));
	EXPECT_EQ(text.Word(), "a");
	EXPECT_EQ(text.Number<int>(), 1);
	text.Next();
	EXPECT_TRUE(text.At(1));
	text.Skip();
	EXPECT_EQ(text.Word(), "d");
	text.Next();
	EXPECT_TRUE(text.At(0));
	EXPECT_EQ(text.Word(), "e");
	text.Next();
	EXPECT_TRUE(text.Done());
	EXPECT_THROW(text.Word(), TextError);
	EXPECT_THROW(TextReader("a b").Next(), TextError);
	EXPECT_THROW(TextReader("\"a").Word(), TextError);
	EXPECT_THROW(TextReader("\"a\\").Word(), TextError);
}
