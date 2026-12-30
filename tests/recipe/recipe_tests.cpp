#include "recipe/attacks.h"
#include "recipe/roads.h"
#include "recipe/triangles.h"

#include <gtest/gtest.h>

#include <chrono>
#include <cmath>
#include <random>
#include <string>

namespace recipe = gmx::recipe;
using Clipper2Lib::Path64;
using Clipper2Lib::Paths64;
using Clipper2Lib::Point64;

namespace
{
	using Joins = std::vector<curvegeometry::CurveJoins>;

	/// Two roads crossing in the middle, both through it
	TestRoads Crossroads(int walks = 3)
	{
		TestRoads roads;
		roads.Add({{-3000, 0, 0}, {0, 0, 0}, {3000, 0, 0}}, 400.0, walks);
		roads.Add({{0, -3000, 0}, {0, 0, 0}, {0, 3000, 0}}, 400.0, walks);
		return roads;
	}

	/// How many surfaces facing up are over a place, sidewalks or road
	int Over(const Joins& joins, double x, double y, bool walks)
	{
		int count = 0;
		for (const auto& curve : joins)
		{
			for (const auto& surface : curve.surfaces)
			{
				if (!surface.bTop || surface.material.empty() == walks)
					continue;
				for (std::size_t t = 0; t < surface.triangles.size(); t += 3)
				{
					const DVector *p[3] = {&surface.vertices[surface.triangles[t]], &surface.vertices[surface.triangles[t + 1]], &surface.vertices[surface.triangles[t + 2]]};
					bool in = true;
					for (int k = 0; k < 3; ++k)
					{
						const DVector &a = *p[k], &b = *p[(k + 1) % 3];
						// clockwise from above
						in = in && (b.x - a.x) * (y - a.y) - (b.y - a.y) * (x - a.x) < 0.0;
					}
					count += in;
				}
			}
		}
		return count;
	}

	void ExpectSound(const Joins& joins)
	{
		for (const auto& curve : joins)
		{
			for (const auto& surface : curve.surfaces)
			{
				ASSERT_EQ(surface.triangles.size() % 3, 0u);
				ASSERT_EQ(surface.coords.size(), surface.vertices.size());
				for (const auto i : surface.triangles)
					ASSERT_LT(i, surface.vertices.size());
				for (const DVector& v : surface.vertices)
					ASSERT_TRUE(std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z));
			}
		}
	}

	bool Same(const Joins& a, const Joins& b)
	{
		if (a.size() != b.size())
			return false;
		for (std::size_t c = 0; c < a.size(); ++c)
		{
			if (a[c].cuts != b[c].cuts || a[c].surfaces.size() != b[c].surfaces.size())
				return false;
			for (std::size_t s = 0; s < a[c].surfaces.size(); ++s)
			{
				const auto &p = a[c].surfaces[s], &q = b[c].surfaces[s];
				if (p.triangles != q.triangles || p.vertices.size() != q.vertices.size())
					return false;
				for (std::size_t v = 0; v < p.vertices.size(); ++v)
				{
					if (p.vertices[v].x != q.vertices[v].x || p.vertices[v].y != q.vertices[v].y || p.vertices[v].z != q.vertices[v].z)
						return false;
				}
			}
		}
		return true;
	}

	double Covered(const recipe::Triangles& triangles)
	{
		double area = 0.0;
		for (const auto& t : triangles)
		{
			EXPECT_GT(recipe::Turn(t[0], t[1], t[2]), 0);
			area += static_cast<double>(recipe::Turn(t[0], t[1], t[2])) * 0.5;
		}
		return area;
	}
}

TEST(Recipe, CrossroadsAreFilled)
{
	const TestRoads roads = Crossroads();
	const Joins joins = recipe::Junctions(roads.curves);
	ASSERT_EQ(joins.size(), 2u);
	ExpectSound(joins);
	for (const auto& curve : joins)
	{
		ASSERT_EQ(curve.cuts.size(), 1u);
		ASSERT_EQ(curve.cuts[0].size(), 1u);
		EXPECT_LT(curve.cuts[0][0].first, 2800.0);
		EXPECT_GT(curve.cuts[0][0].second, 3200.0);
	}
	EXPECT_EQ(Over(joins, 1.3, 2.7, false), 1);
	EXPECT_EQ(Over(joins, 1.3, 2.7, true), 0);
	EXPECT_EQ(Over(joins, 180.3, 190.7, false), 1);
	// a sidewalk round each corner
	for (const double x : {-260.3, 260.3})
	{
		for (const double y : {-255.7, 255.7})
			EXPECT_EQ(Over(joins, x, y, true), 1) << x << " " << y;
	}
}

TEST(Recipe, RoadsThatPassOverEachOtherStayApart)
{
	TestRoads roads;
	roads.Add({{-3000, 0, 0}, {3000, 0, 0}});
	roads.Add({{0, -3000, 500}, {0, 3000, 500}});
	for (const auto& curve : recipe::Junctions(roads.curves))
	{
		EXPECT_TRUE(curve.surfaces.empty());
		for (const auto& cuts : curve.cuts)
			EXPECT_TRUE(cuts.empty());
	}
}

TEST(Recipe, SettingsAreARoadsOwn)
{
	// 60 units out from a corner, filled only when it's round
	const auto filled = [](double corner, bool wide, bool other) {
		TestRoads roads;
		auto& settings = roads.Add({{-3000, 0, 0}, {0, 0, 0}, {3000, 0, 0}}, wide ? 500.0 : 400.0, 0);
		auto& beside = roads.Add({{0, -3000, 0}, {0, 0, 0}, {0, 3000, 0}}, 400.0, 0);
		(other ? beside : settings).recipeValues = {{"junctions.nothing", 5.0}, {"junctions.barecorner", corner}};
		const Joins joins = recipe::Junctions(roads.curves);
		ExpectSound(joins);
		return Over(joins, 260.3, (wide ? 250.0 : 200.0) + 60.7, false);
	};
	EXPECT_EQ(filled(12.0, false, false), 0);
	EXPECT_EQ(filled(0.0, false, false), 0);
	EXPECT_EQ(filled(400.0, false, false), 1);
	// the widest road's counts, and one out of reach is as far as it goes
	EXPECT_EQ(filled(400.0, true, true), 0);
	EXPECT_EQ(filled(1e300, true, false), 1);

	std::string error;
	const auto settings = recipe::SettingsOf(recipe::JunctionScripts(), error);
	ASSERT_EQ(settings.size(), 5u) << error;
	EXPECT_EQ(settings[0].name, "corner");
	EXPECT_EQ(settings[0].usual, 96.0);
	EXPECT_TRUE(recipe::HasSetting("junctions.corner"));
	EXPECT_FALSE(recipe::HasSetting("corner"));
}

TEST(Recipe, SettingsAreChecked)
{
	std::string error;
	for (const char* text : {"Setting('deck0', 1, 0, 2)", "Setting('a b', 1, 0, 2)", "Setting('ok', 3, 0, 2)", "Setting('ok', 0/0, 0, 2)", "Setting('ok', '1', 0, 2)",
			 "Setting('ok', 1, 0, 2) Setting('ok', 1, 0, 2)", "for i = 1, 40 do Setting('ok' .. i, 1, 0, 2) end"})
	{
		EXPECT_TRUE(recipe::SettingsOf({{"some", text}}, error).empty()) << text;
		EXPECT_FALSE(error.empty()) << text;
		error.clear();
	}
	std::vector<curvegeometry::CurveJoins> out;
	EXPECT_FALSE(recipe::Decide({}, {{"some", "function Make() Setting('late', 1, 0, 2) end"}}, {"Make"}, {}, out, error));
}

TEST(Recipe, NoRoadsNoJoins)
{
	EXPECT_TRUE(recipe::Junctions({}).empty());
}

TEST(Recipe, OddRoadsDoNoHarm)
{
	TestRoads roads;
	const double inf = std::numeric_limits<double>::infinity(), nan = std::numeric_limits<double>::quiet_NaN();
	roads.Add({{-3000, 0, 0}, {0, 0, 0}, {3000, 0, 0}});
	roads.Add({{0, 0, 0}, {0, 0, 0}});
	roads.Add({{0, 0, 0}});
	roads.Add({{0, 0, 0}, {1e300, 0, 0}});
	roads.Add({{0, 0, 0}, {0, inf, 0}});
	roads.Add({{nan, 0, 0}, {0, 0, 0}, {0, 900, nan}});
	roads.Add({{0, 0, 0}, {900, 900, 0}, {0, 0, 0}, {900, 900, 0}});
	const Joins joins = recipe::Junctions(roads.curves);
	EXPECT_EQ(joins.size(), roads.curves.size());
	ExpectSound(joins);
}

TEST(Recipe, SameWithoutTheCompiler)
{
	TestRoads roads = Crossroads();
	roads.Add({{3000, 0, 0}, {4200, 900, 60}, {5000, 2500, 120}}, 300.0, 0);
	roads.Add({{3000, 0, 0}, {3100, -2500, 0}}, 500.0, 1);
	recipe::Limits limits;
	Joins compiled, plain;
	std::string error;
	ASSERT_TRUE(recipe::Decide(roads.curves, recipe::JunctionScripts(), recipe::JunctionFunctions(), limits, compiled, error)) << error;
	limits.compile = false;
	ASSERT_TRUE(recipe::Decide(roads.curves, recipe::JunctionScripts(), recipe::JunctionFunctions(), limits, plain, error)) << error;
	EXPECT_TRUE(Same(compiled, plain));
}

TEST(Recipe, ListsCanHaveMoreFields)
{
	const char* const text = R"lua(
function Make()
	local rings, edges = List "group ring x y", List "group ax ay bx by mine more"
	for i = 1, 3000 do
		local x = i * 20
		rings:add(i, 1, x, 0) rings:add(i, 1, x + 10, 0) rings:add(i, 1, x + 10, 10) rings:add(i, 1, x, 10)
	end
	local count = steps.edges(steps.rings(rings), 0, edges)
	if count ~= 12000 or edges:count() ~= count then error("count " .. count) end
	for i = 1, count do
		local e = edges:get(i)
		if e.group < 1 or e.group > 3000 or e.mine ~= 0 or e.more ~= 0 or e.ax < e.group * 20 or e.ax > e.group * 20 + 10 then error("edge " .. i) end
	end
end)lua";
	const TestRoads roads = Crossroads();
	Joins joins;
	std::string error;
	EXPECT_TRUE(recipe::Decide(roads.curves, {{"mine", text}}, {"Make"}, {}, joins, error)) << error;
}

TEST(Recipe, WhatAScriptIsDoneWithGoes)
{
	// 2 MB each and 32 MB for them all
	const char* const text = R"lua(
function Make()
	local rings = List "group ring x y"
	for i = 1, 6000 do
		rings:add(i, 1, i * 20, 0) rings:add(i, 1, i * 20 + 10, 0) rings:add(i, 1, i * 20, 10)
	end
	local first = steps.rings(rings)
	local last = first
	for i = 1, 300 do last = steps.join(last, steps.simple(first, 0.1)) end
	local corners = List "group ring x y"
	if steps.corners(last, corners) ~= 18000 then error("corners") end
	-- and lists: a record of one that's gone does no harm
	local records = {}
	for i = 1, 300 do
		local list = List "a b c d e f g h"
		for j = 1, 40000 do list:add(i, j, 0, 0, 0, 0, 0, 0) end
		records[i] = list:get(40000)
		if i % 9 == 0 then for k = 1, i do records[k].a = -1 end end
		if list:get(1).a ~= i or list:get(39999).b ~= 39999 then error("list " .. i) end
		last = steps.simple(first, 0.1)
	end
end)lua";
	const TestRoads roads = Crossroads();
	recipe::Limits limits;
	limits.stepBytes = std::int64_t{32} << 20;
	Joins joins;
	std::string error;
	EXPECT_TRUE(recipe::Decide(roads.curves, {{"mine", text}}, {"Make"}, limits, joins, error)) << error;
}

TEST(Recipe, SquaresMakeTheSameAsTheWholeMap)
{
	// a town of slanted streets with a long road by its side, over several small squares
	TestRoads roads;
	const auto at = [](double x, double y) { return DVector(x * 0.96 - y * 0.28, x * 0.28 + y * 0.96, 0.0); };
	for (int i = 0; i < 24; ++i)
	{
		std::vector<DVector> along, across;
		for (int j = 0; j < 24; ++j)
		{
			along.push_back(at(j * 2900.0, i * 2900.0));
			across.push_back(at(i * 2900.0, j * 2900.0));
		}
		roads.Add(along, i % 4 ? 400.0 : 900.0, i % 5 ? 3 : 0);
		roads.Add(across, i % 3 ? 400.0 : 700.0, i % 7 ? 3 : 1);
	}
	roads.Add({at(-9000, -1500), at(30000, -1500), at(80000, -1400)}, 1200.0, 0);
	roads.Add({at(-9000, -1200), at(30000, -800), at(80000, -1100)}, 700.0, 0);

	Joins whole, squares;
	std::string error;
	ASSERT_TRUE(recipe::Decide(roads.curves, recipe::JunctionScripts(), recipe::JunctionFunctions(), {}, whole, error)) << error;
	ASSERT_TRUE(recipe::DecideInSquares(roads.curves, recipe::JunctionScripts(), recipe::JunctionFunctions(), {}, squares, error, 32768.0)) << error;
	ASSERT_EQ(whole.size(), squares.size());
	ExpectSound(squares);
	const auto corners = [](const curvegeometry::CurveJoins& curve) {
		std::vector<std::array<double, 3>> all;
		for (const auto& surface : curve.surfaces)
		{
			for (const auto i : surface.triangles)
				all.push_back({surface.vertices[i].x, surface.vertices[i].y, surface.vertices[i].z});
		}
		std::sort(all.begin(), all.end());
		return all;
	};
	std::size_t count = 0;
	for (const auto& curve : whole)
		count += corners(curve).size();
	EXPECT_GT(count, 50000u);
	for (std::size_t c = 0; c < whole.size(); ++c)
	{
		EXPECT_EQ(whole[c].cuts, squares[c].cuts) << c;
		ASSERT_EQ(whole[c].gaps.size(), squares[c].gaps.size());
		for (std::size_t s = 0; s < whole[c].gaps.size(); ++s)
			EXPECT_EQ(whole[c].gaps[s].size(), squares[c].gaps[s].size()) << c;
		EXPECT_EQ(corners(whole[c]), corners(squares[c])) << c;
	}
}

TEST(Recipe, SaysWhereAScriptWentWrong)
{
	const TestRoads roads = Crossroads();
	Joins joins;
	std::string error;
	EXPECT_FALSE(recipe::Decide(roads.curves, {{"mine", "function Make()\n\tlocal x = nil + 1\nend"}}, {"Make"}, {}, joins, error));
	EXPECT_EQ(error.rfind("mine:2:", 0), 0u) << error;
	// in a step's too
	for (const char* step : {"local c = List 'road from to' c:add(99, 0, 1)\nsteps.cuts(c)\nerror()", "local r = List 'group ring x y' r:add(1e12, 1, 0, 0)\nsteps.rings(r)\nerror()"})
	{
		EXPECT_FALSE(recipe::Decide(roads.curves, {{"mine", std::string("function Make() ") + step + " end"}}, {"Make"}, {}, joins, error));
		EXPECT_EQ(error.rfind("mine:2:", 0), 0u) << error;
	}
}

class RecipeAttack : public testing::TestWithParam<Attack>
{
};

TEST_P(RecipeAttack, Held)
{
	const TestRoads roads = Crossroads();
	recipe::Limits limits;
	limits.seconds = 0.3;
	limits.luaBytes = std::size_t{64} << 20;
	limits.stepBytes = std::int64_t{256} << 20;
	Joins joins;
	std::string error;
	const auto start = std::chrono::steady_clock::now();
	recipe::Decide(roads.curves, {{"attack", GetParam().text}}, {"Make"}, limits, joins, error);
	RecordProperty("said", error.c_str());
	EXPECT_EQ(error.find("OPEN"), std::string::npos) << error;
	EXPECT_LT(std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count(), 10.0);
	ExpectSound(joins);
}

INSTANTIATE_TEST_SUITE_P(All, RecipeAttack, testing::ValuesIn(Attacks), [](const testing::TestParamInfo<Attack>& info) {
	std::string name;
	for (const char c : std::string(info.param.name))
		name += std::isalnum(static_cast<unsigned char>(c)) ? c : '_';
	return name;
});

TEST(RecipeLimits, TimeIsUpAlsoInAFinalizer)
{
	// lists let go of, whose finalizers LuaJIT is in for much of the time
	const TestRoads roads = Crossroads();
	recipe::Limits limits;
	limits.seconds = 0.01;
	for (int run = 0; run < 100; ++run)
	{
		Joins joins;
		std::string error;
		recipe::Decide(roads.curves, {{"attack", "function Make() while true do List 'a' end end"}}, {"Make"}, limits, joins, error);
		ASSERT_NE(error.find("took too long"), std::string::npos) << error;
	}
}

TEST(RecipeTriangles, CoverRingsWithHoles)
{
	Paths64 rings = {{{0, 0}, {100000, 0}, {100000, 100000}, {0, 100000}}, {{20000, 20000}, {20000, 40000}, {40000, 40000}, {40000, 20000}},
		{{60000, 60000}, {60000, 80000}, {80000, 80000}, {80000, 60000}}};
	recipe::Budget budget(std::int64_t{1} << 30);
	recipe::Triangles triangles;
	ASSERT_TRUE(recipe::Triangulate(rings, {}, budget, triangles));
	EXPECT_DOUBLE_EQ(Covered(triangles), Clipper2Lib::Area(rings));
}

TEST(RecipeTriangles, CoverTangles)
{
	std::mt19937 random(7);
	for (int run = 0; run < 400; ++run)
	{
		Paths64 rings;
		for (int r = 0; r < 5; ++r)
		{
			Path64 ring;
			for (int i = 0; i < 9; ++i)
				ring.push_back(Point64(static_cast<std::int64_t>(random() % 2000000), static_cast<std::int64_t>(random() % 2000000)));
			rings.push_back(ring);
		}
		rings = Clipper2Lib::Union(rings, Clipper2Lib::FillRule::NonZero);
		recipe::Budget budget(std::int64_t{1} << 30);
		recipe::Triangles triangles;
		ASSERT_TRUE(recipe::Triangulate(rings, {}, budget, triangles)) << run;
		const double area = Clipper2Lib::Area(rings);
		EXPECT_NEAR(Covered(triangles), area, area * 1e-6 + 1e7) << run;
	}
}
