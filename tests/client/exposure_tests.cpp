#include "gmx/client/exposure.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <deque>
#include <utility>
#include <vector>

namespace
{
	using gmx::client::ExposureHold;

	/// Parts of a picture: how bright each is, linear, and how much of it
	using Picture = std::vector<std::pair<double, double>>;

	/// The game's exposure (viewpostprocess.cpp and CMatRenderContextBase::TurnOnToneMapping) at 60 frames a second
	class Game
	{
	public:
		explicit Game(bool holds) : holds_(holds) {}

		double Frame(const Picture& picture, float fov = 75.0f)
		{
			const int bin = frame_ % 17;
			if (bin < 16)
				asked_.push_back({bin, In(picture, bin)});
			++frame_;
			if (asked_.size() > 3)
			{
				share_[static_cast<std::size_t>(asked_.front().first)] = asked_.front().second;
				asked_.pop_front();
			}
			if (frame_ < 24)
				return now_;
			double bright = At(0.02);
			if (bright >= Edge(11) && bright <= Edge(12))
				bright = 0.6;
			const double goal = std::clamp(std::max(0.6 / std::max(bright, 1e-4), 0.03 / std::max(At(0.5), 1e-4)) * now_, 0.5, 2.0);
			last_.push_back(goal);
			if (last_.size() > 10)
				last_.pop_front();
			double sum = 0.0, weights = 0.0;
			for (int i = 0; i < static_cast<int>(last_.size()); ++i)
			{
				const double weight = std::abs(i - 5) / 5.0;
				sum += weight * last_[static_cast<std::size_t>(i)];
				weights += weight;
			}
			double to = sum / weights;
			hold_.View({0.0f, 0.0f, 0.0f}, fov, 1.0f / 60.0f);
			if (holds_)
			{
				hold_.Goal(static_cast<float>(goal), static_cast<float>(now_));
				to = hold_.Goal(static_cast<float>(to), static_cast<float>(now_));
			}
			const double rate = to < now_ ? std::min(6.0, 2.0 + 4.0 * (now_ - to) / 1.5) : 2.0;
			now_ += (to - now_) * std::min(rate / 60.0, 1.0 / 64.0);
			return now_;
		}

		/// The least and the most of the last seconds
		std::pair<double, double> After(const Picture& picture, int seconds, int last)
		{
			double low = 100.0, high = 0.0;
			for (int i = 0; i < seconds * 60; ++i)
			{
				const double now = Frame(picture);
				if (i >= (seconds - last) * 60)
				{
					low = std::min(low, now);
					high = std::max(high, now);
				}
			}
			return {low, high};
		}

	private:
		static double Edge(int bin) { return std::pow(bin / 16.0, 1.5); }

		double In(const Picture& picture, int bin) const
		{
			double all = 0.0;
			for (const auto& [light, share] : picture)
			{
				const double seen = std::min(light * now_, 1.0);
				if (seen >= Edge(bin) && (seen < Edge(bin + 1) || bin == 15))
					all += share;
			}
			return all;
		}

		/// FindLocationOfPercentBrightPixels
		double At(double brightest) const
		{
			double all = 0.0, before = 0.0;
			for (double share : share_)
				all += share;
			for (int bin = 15; bin >= 0; --bin)
			{
				const double here = all > 0.0 ? share_[static_cast<std::size_t>(bin)] / all : 0.0;
				if (here > 0.0 && before + here >= brightest)
					return Edge(bin + 1) - (Edge(bin + 1) - Edge(bin)) * (brightest - before) / here;
				before += here;
			}
			return 0.0;
		}

		bool holds_;
		int frame_ = 0;
		double now_ = 1.0;
		std::array<double, 16> share_{};
		std::deque<std::pair<int, double>> asked_;
		std::deque<double> last_;
		ExposureHold hold_;
	};

	const Picture DarkWithALight = {{0.0152, 0.9}, {1.5, 0.1}};
	const Picture Day = {{0.05, 0.2}, {0.2, 0.4}, {0.35, 0.3}, {0.7, 0.1}};
}

TEST(Exposure, SettlesWhereTheGameSwings)
{
	const auto [low, high] = Game(false).After(DarkWithALight, 60, 20);
	EXPECT_GT(high / low, 1.1);
	const auto [heldLow, heldHigh] = Game(true).After(DarkWithALight, 60, 20);
	EXPECT_LT(heldHigh / heldLow, 1.03);
	// and as bright as somewhere in the swing
	EXPECT_GT(heldLow, low * 0.95);
	EXPECT_LT(heldHigh, high * 1.05);
}

TEST(Exposure, IsTheGamesWhereThatSettles)
{
	Game game(false), held(true);
	for (int i = 0; i < 1200; ++i)
		ASSERT_NEAR(held.Frame(Day), game.Frame(Day), 1e-4) << i;
}

TEST(Exposure, StartsAgainInAnotherView)
{
	Game held(true);
	held.After(DarkWithALight, 60, 20);
	Game game = held;
	for (int i = 0; i < 360; ++i)
		held.Frame(Day, 20.0f);
	const double day = Game(false).After(Day, 20, 1).second;
	EXPECT_NEAR(held.Frame(Day, 20.0f), day, day * 0.1);
	// in the same one what's seen can change as well, that takes longer
	EXPECT_NEAR(game.After(Day, 30, 1).second, day, day * 0.1);
}

TEST(Exposure, CountsTheLastGoalOfAFrame)
{
	ExposureHold hold;
	for (int i = 0; i < 40; ++i)
	{
		hold.View({0.0f, 90.0f, 0.0f}, 75.0f, 0.02f);
		hold.Goal(i % 2 ? 0.5f : 2.0f, 1.0f);
		ASSERT_EQ(hold.Goal(1.5f, 1.0f), 1.5f);
	}
}
