#include "shaderapi/spirvkills.h"

#include <gtest/gtest.h>

#include <initializer_list>

namespace
{
	/// Words of a shader. main is 1, ids go up to 63
	struct Shader
	{
		std::vector<std::uint32_t> words{0x07230203, 0x00010600, 0, 64, 0};

		Shader() { Add(15, {4, 1, 0x6E69616D, 0}); }
		void Add(std::uint32_t op, std::initializer_list<std::uint32_t> more)
		{
			words.push_back(static_cast<std::uint32_t>(more.size() + 1) << 16 | op);
			words.insert(words.end(), more);
		}
		/// A specialization constant and whether it's 0, a boolean
		void Constant(std::uint32_t id, std::uint32_t number, std::uint32_t isZero)
		{
			Add(71, {id, 1, number});
			Add(43, {2, 3, 0});
			Add(50, {2, id, 0});
			Add(52, {4, isZero, 170, id, 3});
		}
		void Function(std::uint32_t id, std::uint32_t label)
		{
			Add(54, {5, id, 0, 6});
			Add(248, {label});
		}
		bool Discards(const std::vector<std::pair<std::uint32_t, std::int32_t>>& constants) const { return SpirvDiscards(words.data(), words.size(), constants); }
		std::vector<std::uint32_t> Without() const { return SpirvWithoutDiscards(words.data(), words.size()); }
	};

	/// if (constant 103 is 0) discard;
	Shader AlphaTested()
	{
		Shader s;
		s.Constant(10, 103, 11);
		s.Function(1, 20);
		s.Add(247, {22, 0});
		s.Add(250, {11, 21, 22});
		s.Add(248, {21});
		s.Add(252, {});
		s.Add(248, {22});
		s.Add(253, {});
		s.Add(56, {});
		return s;
	}
}

TEST(SpirvKills, GoesByItsConstants)
{
	const auto s = AlphaTested();
	EXPECT_TRUE(s.Discards({{103, 0}}));
	EXPECT_FALSE(s.Discards({{103, 1}}));
	EXPECT_TRUE(s.Discards({}));
	EXPECT_TRUE(s.Discards({{102, 1}}));
}

TEST(SpirvKills, OneBehindWhatsWorkedOutLaterCanHappen)
{
	Shader s;
	s.Function(1, 20);
	// a value from a uniform, say
	s.Add(250, {30, 21, 22});
	s.Add(248, {21});
	s.Add(252, {});
	s.Add(248, {22});
	s.Add(253, {});
	EXPECT_TRUE(s.Discards({{103, 1}}));
}

TEST(SpirvKills, FollowsCalls)
{
	Shader s;
	s.Constant(10, 103, 11);
	s.Function(1, 20);
	s.Add(250, {11, 21, 22});
	s.Add(248, {21});
	s.Add(57, {5, 40, 2});
	s.Add(249, {22});
	s.Add(248, {22});
	s.Add(253, {});
	s.Add(56, {});
	s.Function(2, 30);
	s.Add(252, {});
	s.Add(56, {});
	EXPECT_TRUE(s.Discards({{103, 0}}));
	EXPECT_FALSE(s.Discards({{103, 1}}));
}

TEST(SpirvKills, TakesThemOut)
{
	const auto s = AlphaTested();
	const auto made = s.Without();
	ASSERT_EQ(made.size(), s.words.size());
	Shader again;
	again.words = made;
	EXPECT_FALSE(again.Discards({}));
	int changed = 0;
	for (std::size_t i = 0; i < made.size(); ++i)
		changed += made[i] != s.words[i];
	EXPECT_EQ(changed, 1);
	EXPECT_TRUE(again.Without().empty());
}

TEST(SpirvKills, BrokenOneIsLeftAlone)
{
	auto s = AlphaTested();
	s.words.resize(3);
	EXPECT_TRUE(s.Discards({{103, 1}}));
	s = AlphaTested();
	s.words.push_back(9u << 16 | 249);
	EXPECT_TRUE(s.Discards({{103, 1}}));
}
