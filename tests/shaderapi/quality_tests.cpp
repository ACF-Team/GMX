#include "shaderapi/quality.h"

#include <gtest/gtest.h>

namespace
{
	constexpr long long MB = 1ll << 20;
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
		EXPECT_LE(picks[i].flValues[QUALITY_CARD_SMALL], picks[i].flValues[QUALITY_CARD_MIDDLE]) << picks[i].pSetting;
		EXPECT_LE(picks[i].flValues[QUALITY_CARD_MIDDLE], picks[i].flValues[QUALITY_CARD_BIG]) << picks[i].pSetting;
		EXPECT_EQ(QualityPickFor(picks[i].pSetting), &picks[i]);
	}
	EXPECT_EQ(QualityPickFor("gmx_glow_light"), nullptr);
}
