#pragma once

#include <cstdint>
#include <vector>

// A river's course from the points somebody drew: which way it flows, where it falls, and how deep and fast it is along it

namespace gmx::liquid
{
	struct RiverPoint
	{
		double x, y, z;
		/// Times RiverSettings::width
		double radius = 1.0;
	};

	struct RiverSettings
	{
		double width = 256.0;
		double depth = 128.0;
		/// From its higher end to its lower one, whichever was drawn first. Else as drawn
		bool downstream = true;
	};

	/// A line across it
	struct RiverRow
	{
		/// The middle of the surface
		double x, y, z;
		/// Which way it lies, in radians
		double turn;
		double width;
		/// In the middle
		double depth;
		/// Times how fast the river flows
		double speed;
		/// From the first row, level
		double along;
		/// It falls from here to the next row, nothing's between them
		bool drop;
	};

	struct River
	{
		std::vector<RiverRow> rows;
		/// The first row it flows up from, -1 for none
		int up = -1;
	};

	/// Empty for one that's nowhere
	River RiverOf(std::vector<RiverPoint> points, const RiverSettings& settings);
}
