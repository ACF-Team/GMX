#include "gmx/client/sun_cascades.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <random>
#include <vector>

using namespace gmx;
using namespace gmx::client;
using math::Vector3d;

namespace
{
	struct Caster
	{
		Vector3d middle;
		Vector3d half;
		bool leftOut = false;
	};

	double Reach(const Vector3d& axis, const Vector3d& half)
	{
		return std::abs(axis.x) * half.x + std::abs(axis.y) * half.y + std::abs(axis.z) * half.z;
	}

	/// The cascade a point is looked up in, as GmxSunVisibility in gmx_sun.slang, and where: u and v from its middle
	int LookUp(const std::array<SunCascade, SunCascades>& cascades, int count, const Vector3d& point, const Vector3d& normal, double& u, double& v)
	{
		for (int c = 0; c < count; ++c)
		{
			const auto& cascade = cascades[static_cast<std::size_t>(c)];
			const double facing = std::clamp(-math::Dot(normal, cascade.forward), 0.0, 1.0);
			const auto from = point + normal * (cascade.texel * (1.0 + 1.5 * (1.0 - facing))) - cascade.origin;
			u = math::Dot(from, cascade.right);
			v = math::Dot(from, cascade.up);
			const double edge = cascade.extent - 2.0 * cascade.texel;
			if (std::abs(u) <= edge && std::abs(v) <= edge && math::Dot(from, cascade.forward) <= cascade.zFar)
				return c;
		}
		return -1;
	}

	struct Tally
	{
		long long lookups = 0, further = 0, wrong = 0;
		long long casters = 0, leftOut = 0;
		int drawn = 0, early = 0;
	};

	/// A view that flies and turns past casters that move, under a sun that stands still or not
	Tally Fly(unsigned seed, int count, bool leavesOut)
	{
		std::mt19937 random(seed);
		auto unit = [&] { return std::uniform_real_distribution<double>(-1.0, 1.0)(random); };
		auto way = [&] { return math::Normalized(Vector3d{unit(), unit(), unit()} + Vector3d{0.0, 0.0, 1e-3}); };
		const double elevation = (4.0 + 42.0 * (1.0 + unit())) * std::numbers::pi / 180.0;
		double azimuth = std::numbers::pi * unit();
		// out where the map's middle is far away too
		const Vector3d home = Vector3d{unit(), unit(), 0.0} * (seed % 3 == 0 ? 4.0e6 : 2.0e4);
		std::vector<Caster> casters;
		for (int i = 0; i < 260; ++i)
		{
			const double away = std::pow(10.0, 2.0 + 1.6 * (1.0 + unit())), size = std::pow(10.0, 1.0 + 0.8 * (1.0 + unit()));
			casters.push_back({home + Vector3d{unit(), unit(), 0.15 * unit()} * away, Vector3d{1.0 + unit(), 1.0 + unit(), 1.0 + unit()} * size});
		}

		SunKept kept;
		std::array<std::vector<Caster>, SunCascades> maps;
		SunView view;
		view.origin = home + Vector3d{0.0, 0.0, 300.0};
		view.tanAcross = seed % 4 == 3 ? 0.3 : 1.0;
		view.tanUp = view.tanAcross * 9.0 / 16.0;
		Tally tally;
		double turning = 0.0, speed = 0.0;
		for (int frame = 0; frame < 90; ++frame)
		{
			if (frame % 15 == 0)
			{
				turning = random() % 3 == 0 ? 40.0 * unit() : 5.0 * unit();
				speed = random() % 3 == 0 ? 3000.0 * unit() : 60.0 * unit();
			}
			view.angles[0] = static_cast<float>(std::clamp(view.angles[0] + 0.5 * turning * unit(), -89.0, 89.0));
			view.angles[1] += static_cast<float>(turning);
			view.origin += ViewForward(view.angles) * speed;
			if (random() % 40 == 0)
				view.origin = home + Vector3d{unit(), unit(), 0.1} * 20000.0;
			// just less than what has them all drawn again
			if (seed % 5 >= 3 && frame % 30 >= 8)
				azimuth += 0.0015;
			const Vector3d sun{std::cos(elevation) * std::cos(azimuth), std::cos(elevation) * std::sin(azimuth), -std::sin(elevation)};
			for (auto& caster : casters)
				caster.middle += Vector3d{unit(), unit(), unit()} * (random() % 50 == 0 ? 2000.0 : 20.0);

			auto cascades = FitSunCascades(view, sun, 2048, leavesOut);
			SunMoment now;
			now.eye = view.origin;
			now.frame = frame;
			now.count = count;
			now.leavesOut = leavesOut;
			const auto draw = kept.Choose(cascades, now);
			kept.Keep(cascades, draw, now);
			for (int c = 0; c < count; ++c)
			{
				const auto at = static_cast<std::size_t>(c);
				if (!draw[at])
					continue;
				++tally.drawn;
				tally.early += c > 0 && (frame + c) % (c == 1 ? 2 : c == 2 ? 4 : 1000) != 0;
				maps[at] = casters;
				for (auto& caster : maps[at])
				{
					caster.leftOut = kept.leftOut[at].LeavesOut(caster.middle, caster.half);
					++tally.casters;
					tally.leftOut += caster.leftOut;
				}
			}

			// points along the sun behind what's missing, and beside it
			for (int c = 1; c < count; ++c)
			{
				const auto at = static_cast<std::size_t>(c);
				const double texel = cascades[at].texel;
				for (const auto& missing : maps[at])
				{
					if (!missing.leftOut)
						continue;
					for (int i = 0; i < 3; ++i)
					{
						const auto normal = way();
						const auto point = missing.middle + Vector3d{missing.half.x * unit(), missing.half.y * unit(), missing.half.z * unit()} * 1.3 +
							cascades[at].right * (6.0 * texel * unit()) + cascades[at].up * (6.0 * texel * unit()) + sun * std::pow(10.0, 3.0 * (1.0 + std::sqrt(std::abs(unit()))) - (random() % 2) * 2.5);
						double u = 0.0, v = 0.0;
						const int read = LookUp(cascades, count, point, normal, u, v);
						++tally.lookups;
						if (read <= 0)
							continue;
						++tally.further;
						// everything that isn't in the one it reads
						const auto& cascade = cascades[static_cast<std::size_t>(read)];
						for (const auto& caster : maps[static_cast<std::size_t>(read)])
						{
							if (!caster.leftOut)
								continue;
							const auto from = caster.middle - cascade.origin;
							const double near = SunLooseBounds + 2.5 * cascade.texel;
							tally.wrong += std::abs(math::Dot(from, cascade.right) - u) <= Reach(cascade.right, caster.half) + near &&
								std::abs(math::Dot(from, cascade.up) - v) <= Reach(cascade.up, caster.half) + near;
						}
					}
				}
			}
		}
		return tally;
	}
}

TEST(SunCascades, NothingLooksForWhatIsLeftOut)
{
	Tally all;
	for (unsigned seed = 0; seed < 240; ++seed)
	{
		const auto one = Fly(seed, seed % 7 == 6 ? 3 : 4, true);
		EXPECT_EQ(one.wrong, 0) << "seed " << seed;
		all.lookups += one.lookups;
		all.further += one.further;
		all.casters += one.casters;
		all.leftOut += one.leftOut;
		all.drawn += one.drawn;
		all.early += one.early;
	}
	std::printf("%lld lookups, %lld of them in a further cascade, %lld of %lld casters left out, %d cascades drawn, %d of them early\n", all.lookups, all.further,
		all.leftOut, all.casters, all.drawn, all.early);
	EXPECT_GT(all.further, 10000);
	EXPECT_GT(all.leftOut, all.casters / 20);
}

TEST(SunCascades, LeavesNothingOutUnlessAsked)
{
	const auto one = Fly(1, 4, false);
	EXPECT_EQ(one.leftOut, 0);
}

TEST(SunCascades, NearerOnesReachFurther)
{
	SunView view;
	view.angles[1] = 30.0f;
	const auto sun = math::Normalized(Vector3d{0.3, 0.5, -0.4});
	const auto apart = FitSunCascades(view, sun, 2048, false), shared = FitSunCascades(view, sun, 2048, true);
	for (std::size_t c = 0; c < SunCascades; ++c)
	{
		// nothing else about them changes
		EXPECT_EQ(apart[c].origin.x, shared[c].origin.x);
		EXPECT_EQ(apart[c].extent, shared[c].extent);
		EXPECT_GE(shared[c].zFar, apart[c].zFar);
		if (c > 0)
			EXPECT_GT(math::Dot(shared[c - 1].origin, sun) + shared[c - 1].zFar, math::Dot(shared[c].origin, sun) + shared[c].zFar);
	}
	EXPECT_NEAR(apart.back().zFar, shared.back().zFar, 1e-6);
}

TEST(SunCascades, KeepsNoneFromAnotherView)
{
	// two views in turns, as with a camera of Lua's, and one that turns round
	const auto sun = math::Normalized(Vector3d{0.4, 0.2, -0.6});
	for (const bool turns : {false, true})
	{
		SunKept kept;
		for (int frame = 0; frame < 40; ++frame)
		{
			SunView view;
			if (turns)
				view.angles[1] = frame % 3 == 0 ? 0.0f : 170.0f;
			else
				view.origin = frame % 2 == 0 ? Vector3d{} : Vector3d{30000.0, 9000.0, 500.0};
			SunMoment now;
			now.eye = view.origin;
			now.frame = frame;
			const auto fitted = FitSunCascades(view, sun, 2048, false);
			auto cascades = fitted;
			const auto draw = kept.Choose(cascades, now);
			kept.Keep(cascades, draw, now);
			for (std::size_t c = 0; c < SunCascades; ++c)
			{
				const auto off = cascades[c].origin - fitted[c].origin;
				EXPECT_LE(std::abs(math::Dot(off, fitted[c].right)), SunSlack * fitted[c].extent) << "frame " << frame << ", cascade " << c;
				EXPECT_LE(std::abs(math::Dot(off, fitted[c].up)), SunSlack * fitted[c].extent) << "frame " << frame << ", cascade " << c;
			}
		}
	}
}
