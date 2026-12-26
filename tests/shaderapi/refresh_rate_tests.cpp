#include "shaderapi/vkrefresh.h"

#include <gtest/gtest.h>

#include <iterator>

namespace
{
	constexpr ScreenMode_t Modes[] = {{1920, 1080, 60}, {1920, 1080, 120}, {1920, 1080, 144}, {2560, 1440, 59}, {2560, 1440, 60}, {2560, 1440, 120}, {2560, 1440, 165}, {640, 480, 60}};

	unsigned Best(const ScreenMode_t& now, unsigned desktop, unsigned asked = 0)
	{
		return BestRefreshRate(Modes, static_cast<int>(std::size(Modes)), now, desktop, asked);
	}
}

TEST(RefreshRate, GoesBackToTheDesktops)
{
	EXPECT_EQ(Best({2560, 1440, 60}, 165), 165u);
	EXPECT_EQ(Best({2560, 1440, 165}, 165), 0u);
	// one lists 164.9 as 164
	EXPECT_EQ(Best({2560, 1440, 165}, 164), 0u);
	EXPECT_EQ(Best({2560, 1440, 59}, 60), 0u);
}

TEST(RefreshRate, TakesTheHighestTheResolutionHas)
{
	EXPECT_EQ(Best({1920, 1080, 60}, 165), 144u);
	EXPECT_EQ(Best({640, 480, 60}, 165), 0u);
	EXPECT_EQ(Best({800, 600, 60}, 165), 0u);
}

TEST(RefreshRate, PicksOneWhenNoneIsAskedFor)
{
	EXPECT_EQ(Best({2560, 1440, AnyRate}, 165), 165u);
	EXPECT_EQ(Best({640, 480, AnyRate}, 165), 60u);
}

TEST(RefreshRate, LeavesAFasterOneAlone)
{
	EXPECT_EQ(Best({2560, 1440, 165}, 60), 0u);
	EXPECT_EQ(Best({2560, 1440, 0}, 165), 0u);
	EXPECT_EQ(Best({2560, 1440, 60}, 1), 0u);
}

TEST(RefreshRate, GoesByTheCommandLineFirst)
{
	EXPECT_EQ(Best({2560, 1440, 165}, 165, 120), 120u);
	EXPECT_EQ(Best({2560, 1440, 60}, 60, 165), 165u);
	EXPECT_EQ(Best({2560, 1440, 120}, 165, 120), 0u);
}
