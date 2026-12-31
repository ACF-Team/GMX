#include "gmx/client/exposure.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace gmx::client
{
	namespace
	{
		/// Nearer than this it's there
		constexpr float There = 0.002f;
		/// A step after a turn, of the one before
		constexpr float Smaller = 0.15f;
		constexpr float SmallestStep = 0.01f;
		/// Seconds until a step is twice as large
		constexpr float Doubles = 6.0f;
		/// Past where it turned by this much of the way between, or this much of itself, the picture is another one
		constexpr float PastTurns = 0.6f;
		constexpr float PastNow = 0.02f;
		/// Degrees, and how many times as wide
		constexpr float OtherAngle = 5.0f;
		constexpr float OtherFov = 1.1f;
	}

	void ExposureHold::View(const std::array<float, 3>& angles, float fov, float seconds)
	{
		bool other = fov > fov_ * OtherFov || fov * OtherFov < fov_;
		for (std::size_t i = 0; i < 2; ++i)
			other = other || std::fabs(std::remainder(angles[i] - angles_[i], 360.0f)) > OtherAngle;
		if (other)
		{
			angles_ = angles;
			fov_ = fov;
			turns_ = {};
		}
		turns_.step = std::min(turns_.step * std::exp2(seconds / Doubles), 1.0f);
		before_ = turns_;
	}

	float ExposureHold::Goal(float goal, float now)
	{
		turns_ = before_;
		if (turns_.low && turns_.high)
		{
			const float room = std::max((*turns_.high - *turns_.low) * PastTurns, now * PastNow);
			if (now < *turns_.low - room || now > *turns_.high + room)
				turns_ = {};
		}
		const int way = goal > now * (1.0f + There) ? 1 : goal < now * (1.0f - There) ? -1 : 0;
		if (way * turns_.way < 0)
		{
			(way > 0 ? turns_.low : turns_.high) = now;
			if (turns_.low && turns_.high)
			{
				if (*turns_.low > *turns_.high)
					std::swap(turns_.low, turns_.high);
				turns_.step = std::max(turns_.step * Smaller, SmallestStep);
			}
		}
		if (way != 0)
			turns_.way = way;
		return now + (goal - now) * turns_.step;
	}
}
