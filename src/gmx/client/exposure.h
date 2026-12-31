#pragma once

#include <array>
#include <optional>

// The game measures how bright a picture is in 16 steps, one a frame, and sets how bright it should be by that
// (CLuminanceHistogramSystem). Where most of a picture is evenly dark and some of it very bright, a little more light takes
// the dark part from "far too dark" to "too bright", and its brightness swings for as long as the view stays

namespace gmx::client
{
	/// Lets the brightness go where the game wants it, until it has turned round twice in one view. From there its steps get
	/// smaller each time it turns, and slowly larger again in between
	class ExposureHold
	{
	public:
		/// Once a frame, before Goal. fov: degrees. seconds: since the last time
		void View(const std::array<float, 3>& angles, float fov, float seconds);
		/// Where the brightness is to go: goal is the game's, now what it is. The last one asked for in a frame counts
		float Goal(float goal, float now);

	private:
		struct Turns
		{
			/// Which way it goes, 0 when it's there
			int way = 0;
			/// Where it turned up, and down
			std::optional<float> low;
			std::optional<float> high;
			/// Of the way to the game's goal
			float step = 1.0f;
		};

		Turns turns_;
		/// At the frame's start
		Turns before_;
		/// The view it has turned in
		std::array<float, 3> angles_{};
		float fov_ = 0.0f;
	};
}
