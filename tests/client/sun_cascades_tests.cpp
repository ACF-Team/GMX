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

	/// A cascade a point is looked up in, and where: u and v from its middle
	struct LookedUp
	{
		int cascade;
		double u, v;
	};

	/// The cascades a point is looked up in, as GmxSunVisibility in gmx_sun.slang
	std::vector<LookedUp> LookUp(const std::array<SunCascade, SunCascades>& cascades, int count, const Vector3d& point, const Vector3d& normal)
	{
		std::vector<LookedUp> found;
		for (int c = 0; c < count; ++c)
		{
			const auto& cascade = cascades[static_cast<std::size_t>(c)];
			const double facing = std::clamp(-math::Dot(normal, cascade.forward), 0.0, 1.0);
			const auto from = point + normal * (cascade.texel * (1.0 + 1.5 * (1.0 - facing))) - cascade.origin;
			const double u = math::Dot(from, cascade.right), v = math::Dot(from, cascade.up);
			const double edge = cascade.extent - 2.0 * cascade.texel - std::max(std::abs(u), std::abs(v));
			if (edge < 0.0 || math::Dot(from, cascade.forward) > cascade.zFar)
				continue;
			found.push_back({c, u, v});
			if (edge >= SunBlend * cascade.extent)
				break;
		}
		return found;
	}

	/// Whether a view shows a point, itself or in water that's that high
	bool Sees(const SunView& view, Vector3d point, const double* water)
	{
		if (water)
			point.z = 2.0 * *water - point.z;
		const auto from = point - view.origin - view.frame, forward = ViewForward(view.angles);
		const double yaw = view.angles[1] * std::numbers::pi / 180.0, roll = view.angles[2] * std::numbers::pi / 180.0;
		const Vector3d level{std::sin(yaw), -std::cos(yaw), 0.0};
		const auto above = math::Cross(level, forward);
		const double across = math::Dot(from, level), up = math::Dot(from, above), ahead = math::Dot(from, forward);
		return ahead > 0.0 && std::abs(across * std::cos(roll) - up * std::sin(roll)) <= ahead * view.tanAcross &&
			std::abs(up * std::cos(roll) + across * std::sin(roll)) <= ahead * view.tanUp;
	}

	/// Whether the way from a point to the sun goes through a box, and this much around it
	bool Shades(const Caster& caster, double around, const Vector3d& point, const Vector3d& sun)
	{
		double in = 0.0, out = 1e12;
		for (std::size_t i = 0; i < 3; ++i)
		{
			const double from = caster.middle[i] - point[i], half = caster.half[i] + around, way = -sun[i];
			if (std::abs(way) < 1e-12)
			{
				if (std::abs(from) > half)
					return false;
				continue;
			}
			const double a = (from - half) / way, c = (from + half) / way;
			in = std::max(in, std::min(a, c));
			out = std::min(out, std::max(a, c));
		}
		return in <= out;
	}

	struct Tally
	{
		long long lookups = 0, further = 0, both = 0, wrong = 0;
		long long casters = 0, leftOut = 0;
		int drawn = 0, early = 0;
		long long seen = 0;
	};

	/// A view that flies and turns past casters that move, under a sun that stands still or not
	Tally Fly(unsigned seed, int count, bool leavesOut, bool leavesUnseen = false)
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
			view.angles[2] = seed % 3 == 1 ? static_cast<float>(25.0 * std::sin(frame * 0.3)) : 0.0f;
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
			now.view = view;
			now.frame = frame;
			now.count = count;
			now.leavesOut = leavesOut;
			now.leavesUnseen = leavesUnseen;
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
			for (int c = leavesUnseen ? 0 : 1; c < count; ++c)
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
						const double water = home.z - 100.0;
						if (leavesUnseen && !Sees(view, point, nullptr) && !Sees(view, point, &water) && math::Distance(point, view.origin) > SunHandsReach)
							continue;
						++tally.seen;
						++tally.lookups;
						const auto looked = LookUp(cascades, count, point, normal);
						tally.both += looked.size() > 1;
						for (const auto& [read, u, v] : looked)
						{
							if (read < (leavesUnseen ? 0 : 1))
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
								if (leavesUnseen)
								{
									tally.wrong += Shades(caster, near, point, sun);
									continue;
								}
								tally.wrong += std::abs(math::Dot(from, cascade.right) - u) <= Reach(cascade.right, caster.half) + near &&
									std::abs(math::Dot(from, cascade.up) - v) <= Reach(cascade.up, caster.half) + near;
							}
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
		all.both += one.both;
		all.casters += one.casters;
		all.leftOut += one.leftOut;
		all.drawn += one.drawn;
		all.early += one.early;
	}
	std::printf("%lld lookups, %lld of them in a further cascade, %lld of %lld casters left out, %d cascades drawn, %d of them early\n", all.lookups, all.further,
		all.leftOut, all.casters, all.drawn, all.early);
	EXPECT_GT(all.further, 10000);
	EXPECT_GT(all.both, 5000);
	EXPECT_GT(all.leftOut, all.casters / 20);
}

TEST(SunCascades, NothingSeenIsLeftOut)
{
	Tally all;
	for (unsigned seed = 0; seed < 120; ++seed)
	{
		// on its own, and with the other
		const auto one = Fly(seed, 4, seed % 2 == 0, true);
		EXPECT_EQ(one.wrong, 0) << "seed " << seed;
		all.seen += one.seen;
		all.casters += one.casters;
		all.leftOut += one.leftOut;
		all.drawn += one.drawn;
		all.early += one.early;
	}
	std::printf("%lld points of shadows left out seen, %lld of %lld casters left out, %d cascades drawn, %d of them early\n", all.seen, all.leftOut, all.casters, all.drawn,
		all.early);
	EXPECT_GT(all.seen, 10000);
	EXPECT_GT(all.leftOut, all.casters / 5);
}

TEST(SunCascades, WedgeHoldsReflectionsAndHands)
{
	std::mt19937 random(9);
	auto unit = [&] { return std::uniform_real_distribution<double>(-1.0, 1.0)(random); };
	int held = 0, around = 0;
	for (int i = 0; i < 20000; ++i)
	{
		SunView view;
		view.origin = Vector3d{unit(), unit(), unit()} * 5000.0;
		view.angles[0] = static_cast<float>(89.0 * unit());
		view.angles[1] = static_cast<float>(180.0 * unit());
		view.angles[2] = i % 4 == 0 ? static_cast<float>(180.0 * unit()) : 0.0f;
		view.tanAcross = 0.1 + 0.8 * (1.0 + unit());
		view.tanUp = view.tanAcross * 9.0 / 16.0;
		const SunWedge wedge(view);
		around += wedge.AllRound();
		EXPECT_TRUE(wedge.Holds(view));
		auto reflected = view;
		reflected.origin.z = 2.0 * 100.0 * unit() - view.origin.z;
		reflected.angles[0] = -view.angles[0];
		reflected.angles[2] = -view.angles[2];
		EXPECT_TRUE(wedge.Holds(reflected));
		if (wedge.AllRound())
			continue;
		// what it sees, from the hands on out, is never missed
		const auto corner = ViewForward(view.angles);
		const auto point = view.origin + corner * std::pow(10.0, 3.0 * (1.0 + unit())) + math::Normalized(Vector3d{unit(), unit(), unit() + 1e-3}) * SunHandsReach;
		EXPECT_FALSE(wedge.Misses(point, {}, Vector3d{unit(), unit(), unit()} * 1e5, 0.0));
		// its corners too, turned by nearly all it has to spare
		const double yaw = view.angles[1] * std::numbers::pi / 180.0, roll = view.angles[2] * std::numbers::pi / 180.0;
		const Vector3d level{std::sin(yaw), -std::cos(yaw), 0.0};
		const auto above = math::Cross(level, corner);
		const double across = view.tanAcross * (random() % 2 ? 1.0 : -1.0), up = view.tanUp * (random() % 2 ? 1.0 : -1.0), turn = 0.99 * SunSpareTurn * unit() * std::numbers::pi / 180.0;
		const auto way = corner + (level * std::cos(roll) - above * std::sin(roll)) * across + (above * std::cos(roll) + level * std::sin(roll)) * up;
		const Vector3d turned{way.x * std::cos(turn) - way.y * std::sin(turn), way.x * std::sin(turn) + way.y * std::cos(turn), way.z};
		EXPECT_FALSE(wedge.Misses(view.origin + turned * 1e6, {}, {}, 0.0));
		auto away = view;
		away.angles[1] += 180.0f;
		held += wedge.Holds(away);
	}
	EXPECT_EQ(held, 0);
	EXPECT_GT(around, 100);
	EXPECT_LT(around, 12000);
}

TEST(SunCascades, DrawsThemWholeForOtherViews)
{
	SunView view, away;
	away.angles[1] = 180.0f;
	const auto sun = math::Normalized(Vector3d{0.4, 0.2, -0.6});
	SunKept kept;
	SunMoment now;
	now.view = view;
	now.leavesUnseen = true;
	auto frame = [&] {
		auto cascades = FitSunCascades(view, sun, 2048, false);
		const auto draw = kept.Choose(cascades, now);
		kept.Keep(cascades, draw, now);
		++now.frame;
		return draw;
	};
	for (int i = 0; i < 9; ++i)
		frame();
	EXPECT_TRUE(kept.Show(view));
	EXPECT_FALSE(kept.Show(away));
	// all of them but the last, which always is
	now.leavesUnseen = false;
	const auto draw = frame();
	EXPECT_TRUE(draw[0] && draw[1] && draw[2]);
	EXPECT_FALSE(draw[3]);
	EXPECT_TRUE(kept.Show(away));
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
			now.view = view;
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

namespace
{
	/// Where a point is between two texels of a cascade, 0 to 1 each way
	std::array<double, 2> InTexel(const SunCascade& cascade, const Vector3d& point)
	{
		const auto from = point - cascade.origin;
		const double across = math::Dot(from, cascade.right) / cascade.texel, along = math::Dot(from, cascade.up) / cascade.texel;
		return {across - std::floor(across), along - std::floor(along)};
	}

	double Slid(const std::array<double, 2>& a, const std::array<double, 2>& b)
	{
		const auto one = [](double x) { return std::min(std::abs(x), 1.0 - std::abs(x)); };
		return std::max(one(a[0] - b[0]), one(a[1] - b[1]));
	}
}

TEST(SunCascades, TexelsStayPutUnderATurningSun)
{
	// a day of 20 minutes at 120 to 360 frames a second, far from the map's origin
	constexpr double Turn = 2.0 * std::numbers::pi / (20.0 * 60.0 * 240.0);
	SunView view;
	view.frame = {1081344.0, -720896.0, 8192.0};
	SunKept kept;
	std::array<std::array<double, 2>, SunCascades> last{};
	double most = 0.0, mostAtOrigin = 0.0, height = 0.6;
	std::array<std::array<double, 2>, SunCascades> lastAtOrigin{};
	for (int frame = 0; frame < 2000; ++frame)
	{
		height += Turn * (1.25 + 0.75 * std::sin(frame * 1.7));
		const Vector3d sun{-std::cos(height), 0.0, -std::sin(height)};
		view.origin += Vector3d{3.0, 1.7, 0.1};
		view.angles[1] = static_cast<float>(40.0 * std::sin(frame * 0.01));
		auto cascades = FitSunCascades(view, sun, 2048, false, kept.cascades);
		const auto apart = FitSunCascades(view, sun, 2048, false);
		SunMoment now;
		now.view = view;
		now.frame = frame;
		for (std::size_t c = 0; c < SunCascades; ++c)
		{
			const auto point = view.frame + view.origin;
			const auto before = point - Vector3d{3.0, 1.7, 0.1};
			if (frame > 0)
			{
				most = std::max(most, Slid(InTexel(cascades[c], before), last[c]));
				mostAtOrigin = std::max(mostAtOrigin, Slid(InTexel(apart[c], before), lastAtOrigin[c]));
			}
			last[c] = InTexel(cascades[c], point);
			lastAtOrigin[c] = InTexel(apart[c], point);
		}
		std::array<bool, SunCascades> all;
		all.fill(true);
		kept.Keep(cascades, all, now);
	}
	EXPECT_LT(most, 0.05);
	EXPECT_GT(mostAtOrigin, 0.4);
}

TEST(SunCascades, TexelsStayPutUnderAStillSun)
{
	const auto sun = math::Normalized(Vector3d{0.4, 0.2, -0.6});
	const Vector3d point{1081344.0, -720896.0, 400.0};
	SunView view;
	view.frame = point;
	SunKept kept;
	std::array<std::array<double, 2>, SunCascades> first{};
	for (int frame = 0; frame < 2000; ++frame)
	{
		view.origin += Vector3d{71.3, -33.1, 2.9};
		view.angles[1] += 7.0f;
		const auto cascades = FitSunCascades(view, sun, 2048, false, kept.cascades);
		SunMoment now;
		now.view = view;
		now.frame = frame;
		std::array<bool, SunCascades> all;
		all.fill(true);
		kept.Keep(cascades, all, now);
		for (std::size_t c = 0; c < SunCascades; ++c)
		{
			if (frame == 0)
				first[c] = InTexel(cascades[c], point);
			EXPECT_LT(Slid(InTexel(cascades[c], point), first[c]), 1e-4) << "frame " << frame << ", cascade " << c;
		}
	}
}
