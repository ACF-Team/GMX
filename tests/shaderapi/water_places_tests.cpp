#include "shaderapi/waterplaces.h"

#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <vector>

namespace
{
	/// Where water.hlsl reads each of its textures for a place, the way it works that out: from the eye, in float
	std::vector<std::array<float, 2>> Reads(const double (&place)[2], const double (&eye)[3], double time)
	{
		const auto p = WaterPlaces(eye, time, 40.0, 9.0, 128.0);
		const float x = static_cast<float>(place[0] - eye[0]), y = static_cast<float>(place[1] - eye[1]);
		std::vector<std::array<float, 2>> reads;
		for (int i = 0; i < GMX_WATER_FOAMS; ++i)
		{
			const auto* f = p.foams[i];
			reads.push_back({(i == 2 ? y : x) * f[0] + f[1], (i == 2 ? x : y) * f[0] + f[2]});
		}
		for (int i = 0; i < GMX_WATER_RIPPLES; ++i)
		{
			const auto* r = p.ripples[i];
			const float at[2] = {r[0] * x - r[1] * y, r[1] * x + r[0] * y};
			reads.push_back({at[0] + r[2], at[1] + r[3]});
			// its patches come round after 256
			if (i >= GMX_WATER_RIPPLES - 2)
			{
				const auto* patch = p.patches + (i - GMX_WATER_RIPPLES + 2) * 2;
				reads.push_back({(at[0] * 0.7f + patch[0]) / 256.0f, (at[1] * 0.7f + patch[1]) / 256.0f});
			}
		}
		return reads;
	}

	/// How far apart two places in a texture that repeats are
	double Apart(double a, double b)
	{
		return std::abs(a - b - std::round(a - b));
	}
}

TEST(WaterPlaces, StayWhereTheyAreAsTheEyeMoves)
{
	const double ends[] = {128.0, 128.0 / 0.043, 128.0 / 1.93, 4096.0, 40.0};
	for (const double far : {0.0, 1e6, -7.3e7, 4.2e9, 8.5e9})
	{
		for (const double end : ends)
		{
			for (int way = 0; way < 4; ++way)
			{
				// one on each side of where it comes round
				const double round = std::floor(far / end) * end;
				double before[3]{round, round, 100.0}, after[3]{round, round, 100.0};
				before[way % 2] -= way < 2 ? 0.5 : 0.001;
				after[way % 2] += way < 2 ? 0.5 : 0.001;
				const double place[2]{round + 90.0, round - 210.0};
				const auto a = Reads(place, before, 5000.0), b = Reads(place, after, 5000.0);
				for (std::size_t i = 0; i < a.size(); ++i)
				{
					EXPECT_LT(Apart(a[i][0], b[i][0]), 3e-5) << "read " << i << " at " << round << " of " << end;
					EXPECT_LT(Apart(a[i][1], b[i][1]), 3e-5) << "read " << i << " at " << round << " of " << end;
				}
			}
		}
	}
}

TEST(WaterPlaces, StayWithinOnceAround)
{
	const double eye[3]{-8.59e9, 8.59e9, 0.0};
	const auto p = WaterPlaces(eye, 1e7, 40.0, 9.0, 128.0);
	for (const auto& foam : p.foams)
		EXPECT_TRUE(foam[1] >= 0.0f && foam[1] <= 1.0f && foam[2] >= 0.0f && foam[2] <= 1.0f);
	for (const auto& ripples : p.ripples)
		EXPECT_TRUE(ripples[2] >= 0.0f && ripples[2] <= 1.0f && ripples[3] >= 0.0f && ripples[3] <= 1.0f);
	for (const float patch : p.patches)
		EXPECT_TRUE(patch >= 0.0f && patch <= 256.0f);
}
