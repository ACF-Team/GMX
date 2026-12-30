#include "gmx/liquid/join.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <memory>

namespace
{
	using namespace gmx::liquid;
	using gmx::recipe::LiquidBody;
	using gmx::recipe::LiquidSurface;
	using gmx::recipe::NoLiquid;

	LiquidBody BodyOf(std::int32_t material, double height, double blend = 1000.0)
	{
		return {material, -1, 32, 0, height, 100.0, 0.0, 0.0, 0.0, blend, 0};
	}

	std::vector<LiquidBody> Two() { return {BodyOf(3, 0), BodyOf(4, 0)}; }

	Area AreaOf(double height, const Area::Ring& ring, std::uint32_t body = 1)
	{
		gmxmap::Sea sea{};
		sea.surface = height;
		sea.bottom = height - 100.0;
		Area area(sea, {ring});
		area.body = body;
		return area;
	}

	/// 200 wide along x at y 0, from from to to, height falling from high to low, each row's share from share(x)
	template <class Share>
	LiquidSurface Strip(double from, double to, double high, double low, std::uint32_t body, std::uint32_t other, Share share, double speed = 100.0)
	{
		LiquidSurface made;
		const int parts = static_cast<int>((to - from) / 100.0);
		for (int i = 0; i <= parts; ++i)
		{
			const double t = static_cast<double>(i) / parts, x = from + (to - from) * t;
			for (double y : {-100.0, 0.0, 100.0})
				made.corners.push_back({static_cast<float>(x), static_cast<float>(y), static_cast<float>(high + (low - high) * t), 50.0f, {static_cast<float>(speed), 0.0f}, static_cast<float>(share(x)), 0.0});
			const auto at = static_cast<std::uint32_t>(i * 3);
			for (std::uint32_t k = 0; i && k < 2; ++k)
			{
				made.triangles.push_back({{at - 3 + k, at + k, at + k + 1}, body, other, 1});
				made.triangles.push_back({{at - 3 + k, at + k + 1, at - 2 + k}, body, other, 1});
			}
		}
		return made;
	}

	std::vector<std::unique_ptr<Surface>> SurfacesOf(std::vector<Part> parts)
	{
		std::vector<std::unique_ptr<Surface>> surfaces;
		for (auto& part : parts)
			surfaces.push_back(std::make_unique<Surface>(part.corner, std::move(part.near)));
		return surfaces;
	}
}

TEST(LiquidJoin, ARiverBecomesTheLakeItRunsInto)
{
	// the ground's over the lake up to x 2000, but for the river's own bed. The lake goes on from there
	const Area lake = AreaOf(0.0, {{1500, -5000}, {9000, -5000}, {9000, 5000}, {1500, 5000}});
	const Ground ground = [](double x, double y, double, double& height) {
		height = x < 2000.0 && std::abs(y) > 80.0 ? 40.0 : -80.0;
		return true;
	};
	std::vector<Part> parts(1);
	parts[0].near = parts[0].far = Strip(0, 4000, 60, -2, 0, 1, [](double x) { return std::clamp((x - 3000.0) / 1000.0, 0.0, 1.0); });
	std::vector<int> order;
	Join(parts, {{&lake, {}}}, Two(), ground, order);
	EXPECT_GT(order[0], order[1]);
	double before = 1e9;
	for (std::size_t c = 0; c < parts[0].near.corners.size(); ++c)
	{
		const auto& corner = parts[0].near.corners[c];
		const bool side = c % 3 != 1;
		if (corner.x < 1500.0f)
			EXPECT_EQ(corner.share, 0.0f) << corner.x;
		// its sides over the lake are the lake's, in its own bed they're under the banks
		if (side)
			EXPECT_EQ(corner.share, corner.x < 2000.0f ? 0.0f : 1.0f) << corner.x;
		EXPECT_NEAR(corner.flow[0], 100.0 * (1.0 - corner.share), 1e-3);
		// its ripples are the lake's by half way
		if (corner.share >= 0.5f)
			EXPECT_EQ(corner.ripples[0], 0.0f);
		else
			EXPECT_LE(corner.ripples[0], corner.flow[0]);
		if (corner.share == 0.0f)
			EXPECT_EQ(corner.ripples[0], corner.flow[0]);
		if (corner.x >= 2000.0f)
			EXPECT_GE(corner.z, 0.0f) << corner.x;
		if (corner.share == 1.0f)
			EXPECT_EQ(corner.z, 0.0f);
		if (!side)
		{
			EXPECT_LE(corner.z, before);
			before = corner.z;
		}
	}
	EXPECT_EQ(parts[0].near.corners.back().share, 1.0f);
	EXPECT_EQ(parts[0].near.triangles.back().other, 1u);
	EXPECT_EQ(parts[0].near.triangles.front().other, NoLiquid);
}

TEST(LiquidJoin, AStreamBecomesTheRiver)
{
	std::vector<Part> parts(2);
	parts[0].near = Strip(0, 6000, 100, 40, 0, NoLiquid, [](double) { return 0.0; }, 250.0);
	// it ends over the river's middle, a little under it
	parts[1].corner = {1000, 0, 0};
	parts[1].near = Strip(0, 2000, 89, 68, 1, 0, [](double x) { return std::clamp((x - 1000.0) / 1000.0, 0.0, 1.0); });
	const auto river = parts[0].near;
	std::vector<int> order;
	const Ground none = [](double, double, double, double&) { return false; };
	Join(parts, {}, Two(), none, order);
	EXPECT_GT(order[1], order[0]);
	for (std::size_t c = 0; c < river.corners.size(); ++c)
		EXPECT_EQ(parts[0].near.corners[c].z, river.corners[c].z);
	const auto& end = parts[1].near.corners[parts[1].near.corners.size() - 2];
	EXPECT_EQ(end.share, 1.0f);
	EXPECT_NEAR(end.z, 70.0, 0.01);
	EXPECT_NEAR(end.flow[0], 250.0, 0.01);
	EXPECT_NEAR(end.ripples[0], 250.0, 0.01);
	EXPECT_EQ(parts[1].near.triangles.back().other, 0u);
}

TEST(LiquidJoin, SquaresGoOnFromEachOther)
{
	// a river along a lake, cut in two at x 1000: there's no end there
	const Area lake = AreaOf(0.0, {{-5000, -5000}, {9000, -5000}, {9000, 5000}, {-5000, 5000}});
	std::vector<Part> parts(2);
	const auto none = [](double) { return 0.0; };
	parts[0].near = Strip(0, 1000, 0, 0, 0, NoLiquid, none);
	parts[1].corner = {1000, 0, 0};
	parts[1].near = Strip(0, 1000, 0, 0, 0, NoLiquid, none);
	std::vector<int> order;
	Join(parts, {{&lake, {}}}, Two(), [](double, double, double, double& height) { return height = -80.0, true; }, order);
	EXPECT_EQ(parts[0].near.corners[1].share, 1.0f);
	EXPECT_EQ(parts[0].near.corners[parts[0].near.corners.size() - 2].share, 0.0f);
	EXPECT_EQ(parts[1].near.corners[1].share, 0.0f);
	EXPECT_EQ(parts[1].near.corners[parts[1].near.corners.size() - 2].share, 1.0f);
	EXPECT_EQ(parts[1].near.corners[0].share, 1.0f);
}

TEST(LiquidJoin, WhatsFurtherUpHasNothingToDoWithIt)
{
	const Area lake = AreaOf(-500.0, {{-5000, -5000}, {9000, -5000}, {9000, 5000}, {-5000, 5000}});
	std::vector<Part> parts(1);
	parts[0].near = Strip(0, 1000, 0, 0, 0, 1, [](double) { return 0.5; });
	std::vector<int> order;
	Join(parts, {{&lake, {}}}, Two(), [](double, double, double, double&) { return false; }, order);
	for (const auto& corner : parts[0].near.corners)
		EXPECT_EQ(corner.share, 0.0f);
	EXPECT_EQ(parts[0].near.triangles.front().other, NoLiquid);
	EXPECT_EQ(order[0], 0);
}

TEST(LiquidJoin, KnowsWhereOutlinesTouch)
{
	const std::vector<Area::Ring> left{{{0, 0}, {100, 0}, {100, 200}, {0, 200}}}, right{{{100, 50}, {300, 50}, {300, 150}, {100, 150}}}, away{{{101.5, 0}, {300, 0}, {300, 200}, {101.5, 200}}};
	const auto at = TouchAt(left, right);
	ASSERT_TRUE(at);
	EXPECT_EQ((*at)[0], 100.0);
	EXPECT_EQ((*at)[1], 100.0);
	EXPECT_FALSE(TouchAt(left, away));
	EXPECT_FALSE(TouchAt({}, right));
}

TEST(LiquidJoin, SeasFadeOverTheirLine)
{
	// they share the line from (0, -3000) over (0, 0) to (2000, 1000)
	const Area::Ring left{{-9000, -3000}, {0, -3000}, {0, 0}, {2000, 1000}, {2000, 6000}, {-9000, 6000}}, right{{0, -3000}, {9000, -3000}, {9000, 6000}, {2000, 6000}, {2000, 1000}, {0, 0}};
	const Area a = AreaOf(20.0, left, 0), b = AreaOf(20.0, right, 1);
	const std::vector<Outlined> areas{{&a, {left}}, {&b, {right}}};
	const auto seams = SurfacesOf(Between(areas, {BodyOf(3, 20), BodyOf(4, 20, 600)}, {-1e4, -1e4}, {1e4, 1e4}));
	ASSERT_EQ(seams.size(), 6u);
	// how much of b there is to see: a's own side has b's strip over it, b's side a's
	const auto ofB = [&](double x, double y) {
		double much = a.Inside(x, y) ? 0.0 : 1.0;
		int found = 0;
		for (const auto& seam : seams)
		{
			if (Place place; seam->At(x, y, 20, place))
			{
				double share = -1.0;
				for (std::uint32_t t = 0; t < seam->Made().triangles.size() && share < 0.0; ++t)
				{
					const auto& triangle = seam->Made().triangles[t];
					const auto &p = seam->Made().corners[triangle.corners[0]], &q = seam->Made().corners[triangle.corners[1]], &r = seam->Made().corners[triangle.corners[2]];
					const double px = x - seam->Corner()[0], py = y - seam->Corner()[1], whole = (q.x - p.x) * (r.y - p.y) - (q.y - p.y) * (r.x - p.x);
					const double u = ((px - p.x) * (r.y - p.y) - (py - p.y) * (r.x - p.x)) / whole, v = ((q.x - p.x) * (py - p.y) - (q.y - p.y) * (px - p.x)) / whole;
					if (u >= -1e-6 && v >= -1e-6 && u + v <= 1.000001)
						share = p.share + (q.share - p.share) * u + (r.share - p.share) * v;
				}
				EXPECT_GE(share, 0.49);
				much = place.body == 1 ? 1.0 - share : share;
				++found;
			}
		}
		EXPECT_LE(found, 1) << x << " " << y;
		return much;
	};
	EXPECT_EQ(ofB(-400, -1000), 0.0);
	EXPECT_NEAR(ofB(-150, -1000), 0.25, 0.01);
	EXPECT_NEAR(ofB(-0.5, -1000), 0.5, 0.01);
	EXPECT_NEAR(ofB(0.5, -1000), 0.5, 0.01);
	EXPECT_NEAR(ofB(150, -1000), 0.75, 0.01);
	EXPECT_EQ(ofB(400, -1000), 1.0);
	// no step across any of it, the bend too
	for (double y = -2500; y < 900; y += 37.3)
	{
		double before = ofB(-900 + y * 0.5, y + 0.1);
		for (double x = -890 + y * 0.5; x < 2500; x += 5.1)
		{
			const double now = ofB(x, y + 0.1);
			EXPECT_LT(std::abs(now - before), 0.05) << x << " " << y;
			before = now;
		}
	}
	// the same material has nothing to fade
	EXPECT_TRUE(Between(areas, {BodyOf(3, 20), BodyOf(3, 20)}, {-1e4, -1e4}, {1e4, 1e4}).empty());
	// and only where there's a map
	for (const auto& seam : SurfacesOf(Between(areas, {BodyOf(3, 20), BodyOf(4, 20, 600)}, {-1e4, -2000}, {1e4, -100})))
		EXPECT_TRUE(seam->Bounds().min[1] >= -2000.0 && seam->Bounds().max[1] <= -100.0);
}
