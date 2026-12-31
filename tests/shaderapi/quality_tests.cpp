#include "shaderapi/quality.h"

#include <gtest/gtest.h>

#include <limits>
#include <string_view>

namespace
{
	constexpr long long MB = 1ll << 20;

	float HowMuch(const QualityPick_t& pick, QualityCard_t card)
	{
		// 0 draws all of the map
		if (std::string_view(pick.pSetting) == "gmx_view_distance" && pick.flValues[card] == 0.0f)
			return std::numeric_limits<float>::infinity();
		return pick.flValues[card];
	}
}

TEST(Quality, GoesByTheCardsMemory)
{
	EXPECT_EQ(QualityCard(2048 * MB, false), QUALITY_CARD_SMALL);
	EXPECT_EQ(QualityCard(3072 * MB, false), QUALITY_CARD_SMALL);
	EXPECT_EQ(QualityCard(4020 * MB, false), QUALITY_CARD_MIDDLE);
	EXPECT_EQ(QualityCard(6144 * MB, false), QUALITY_CARD_MIDDLE);
	EXPECT_EQ(QualityCard(8095 * MB, false), QUALITY_CARD_BIG);
	EXPECT_EQ(QualityCard(11048 * MB, false), QUALITY_CARD_BIG);
	// has all of the PC's memory
	EXPECT_EQ(QualityCard(16384 * MB, true), QUALITY_CARD_SMALL);
}

TEST(Quality, ABiggerCardNeverGetsLess)
{
	int count = 0;
	const QualityPick_t* picks = QualityPicks(count);
	ASSERT_GT(count, 0);
	for (int i = 0; i < count; ++i)
	{
		EXPECT_LE(HowMuch(picks[i], QUALITY_CARD_SMALL), HowMuch(picks[i], QUALITY_CARD_MIDDLE)) << picks[i].pSetting;
		EXPECT_LE(HowMuch(picks[i], QUALITY_CARD_MIDDLE), HowMuch(picks[i], QUALITY_CARD_BIG)) << picks[i].pSetting;
		EXPECT_EQ(QualityPickFor(picks[i].pSetting), &picks[i]);
	}
	EXPECT_EQ(QualityPickFor("gmx_glow_light"), nullptr);
}

TEST(Quality, OnlyABigCardKeepsAll)
{
	EXPECT_EQ(QualityKept(QUALITY_CARD_BIG), 1.0f);
	EXPECT_LT(QualityKept(QUALITY_CARD_MIDDLE), 1.0f);
	EXPECT_LT(QualityKept(QUALITY_CARD_SMALL), QualityKept(QUALITY_CARD_MIDDLE));
	EXPECT_GT(QualityKept(QUALITY_CARD_SMALL), 0.0f);
}
