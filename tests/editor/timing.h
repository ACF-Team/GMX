#pragma once

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <limits>
#include <vector>

/// The middle of a few runs, in milliseconds each. most is far past what it should take, for something that grew with the
/// square of the map
template <class Fn>
double Time(const char* what, int runs, Fn&& fn, double most = std::numeric_limits<double>::infinity())
{
	std::vector<double> times;
	for (int i = 0; i < runs; ++i)
	{
		const auto start = std::chrono::steady_clock::now();
		fn(i);
		times.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
	}
	std::ranges::sort(times);
	const double middle = times[times.size() / 2];
	std::printf("%-44s %9.4f ms, at most %9.4f\n", what, middle, times.back());
	EXPECT_LE(middle, most) << what;
	return middle;
}
