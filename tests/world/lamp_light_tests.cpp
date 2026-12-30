#include "gmx/world/lamp_light.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>

using namespace gmx::world;

namespace
{
	gmxmap::Light LightOf(float constant, float linear, float quadratic, float distance = 0.0f)
	{
		gmxmap::Light light{};
		light.color[0] = light.color[1] = light.color[2] = 1.0f;
		light.constant = constant;
		light.linear = linear;
		light.quadratic = quadratic;
		light.distance = distance;
		light.normal[0] = 1.0f;
		light.behind = 1.0f;
		return light;
	}

	/// vrad's light on level ground, from GatherSampleStandardLightSSE
	double Vrad(const gmxmap::Light& light, double x, double y, double high)
	{
		const double d = std::sqrt(x * x + y * y + high * high), dot = high / d;
		const double cap = light.quadratic < 0.0f && light.fadeTo > 0.0f ? light.fadeFrom : 1e22, at = std::min(d, cap);
		double falloff = 1.0 / (light.constant + at * light.linear + at * at * light.quadratic);
		if (light.flags & gmxmap::LightIsSpot)
		{
			const double dot2 = (x * light.normal[0] + y * light.normal[1] - high * light.normal[2]) / d;
			if (dot2 <= light.outer)
				return 0.0;
			falloff *= dot2;
			if (dot2 <= light.inner)
				falloff *= std::pow(std::clamp((dot2 - light.outer) / (light.inner - light.outer), 0.0, 1.0), light.exponent != 0.0f ? light.exponent : 1.0f);
		}
		if (light.fadeTo > light.fadeFrom)
		{
			const double t = 1.0 - std::clamp((d - light.fadeFrom) / (light.fadeTo - light.fadeFrom), 0.0, 1.0);
			falloff *= t * t * t * (t * (t * 6.0 - 15.0) + 10.0);
		}
		return falloff * dot;
	}
}

TEST(LampLight, AsVradHasIt)
{
	auto hard = LightOf(0.5f, 0.001f, 0.00002f);
	hard.fadeFrom = 800.0f, hard.fadeTo = 1000.0f;
	auto soft = LightOf(0.5f, 0.01f, -0.000004f);
	soft.fadeFrom = 1250.0f, soft.fadeTo = 12500.0f;
	for (const auto& light : {LightOf(0.0f, 0.0f, 0.0001f), LightOf(0.0f, 0.01f, 0.0f), LightOf(1.0f, 0.0f, 0.0f), LightOf(0.2f, 0.005f, 0.00004f), hard, soft})
	{
		for (const float high : {64.0f, 128.0f, 500.0f})
		{
			const auto shape = ShapeOf(light, 1.0f, high);
			for (float away = 0.0f; away < 12000.0f; away += 50.0f)
				EXPECT_NEAR(Shine(shape, away * 0.6f, away * 0.8f, high), Vrad(light, away * 0.6f, away * 0.8f, high), std::max(0.0004, 0.001 * Vrad(light, 0.0, 0.0, high))) << high << " high, " << away << " away, linear " << light.linear;
		}
	}
}

TEST(LampLight, SpotsAsVradHasThem)
{
	for (const float exponent : {0.0f, 1.0f, 3.0f})
	{
		for (const double pitch : {90.0, 60.0, 30.0, 0.0})
		{
			auto light = LightOf(0.0f, 0.0f, 0.0001f);
			light.flags = gmxmap::LightIsSpot;
			light.normal[0] = static_cast<float>(std::cos(pitch * std::numbers::pi / 180.0));
			light.normal[2] = static_cast<float>(-std::sin(pitch * std::numbers::pi / 180.0));
			light.inner = std::cos(0.4f);
			light.outer = std::cos(0.8f);
			light.exponent = exponent;
			const auto shape = ShapeOf(light, 1.0f, 200.0f);
			for (float y = -900.0f; y <= 900.0f; y += 60.0f)
			{
				for (float x = -900.0f; x <= 900.0f; x += 60.0f)
					EXPECT_NEAR(Shine(shape, x, y, 200.0f), Vrad(light, x, y, 200.0), 0.0004) << pitch << " down, at " << x << " " << y;
			}
		}
	}
}

TEST(LampLight, EndsWhereItSays)
{
	const auto shape = ShapeOf(LightOf(0.0f, 0.01f, 0.0f, 1600.0f), 1.0f, 500.0f);
	EXPECT_FLOAT_EQ(shape.fadeTo, 1600.0f);
	EXPECT_EQ(Shine(shape, 1520.0f, 0.0f, 500.0f), 0.0f);
	EXPECT_NEAR(Shine(shape, 600.0f, 0.0f, 500.0f), Vrad(LightOf(0.0f, 0.01f, 0.0f), 600.0, 0.0, 500.0), 1e-5) << "it only fades over the second half";
	for (float away = 0.0f; away < 1600.0f; away += 10.0f)
		EXPECT_GE(Shine(shape, away, 0.0f, 500.0f), Shine(shape, away + 10.0f, 0.0f, 500.0f));
	// one without an end where it's too faint to see
	EXPECT_LT(ShapeOf(LightOf(0.0f, 0.0f, 0.0001f), 1.0f, 100.0f).fadeTo, 2000.0f);
	EXPECT_EQ(ShapeOf(LightOf(1.0f, 0.0f, 0.0f), 1.0f, 100.0f).fadeTo, LampReach);
}

TEST(LampLight, BiggerOnesShineAsMuchFurther)
{
	const auto light = LightOf(0.1f, 0.002f, 0.00001f, 1600.0f);
	const auto one = ShapeOf(light, 1.0f, 500.0f), two = ShapeOf(light, 2.0f, 1000.0f);
	for (float away = 0.0f; away < 1600.0f; away += 100.0f)
		EXPECT_NEAR(Shine(one, away, 0.0f, 500.0f), Shine(two, away * 2.0f, 0.0f, 1000.0f), 1e-6);
}

TEST(LampLight, LessGoesBehindThePost)
{
	auto light = LightOf(0.0f, 0.0f, 0.0001f);
	const auto even = ShapeOf(light, 1.0f, 500.0f);
	light.behind = 0.25f;
	const auto shape = ShapeOf(light, 1.0f, 500.0f);
	EXPECT_FLOAT_EQ(Shine(shape, 600.0f, 0.0f, 500.0f), Shine(even, 600.0f, 0.0f, 500.0f));
	EXPECT_FLOAT_EQ(Shine(shape, -600.0f, 0.0f, 500.0f), Shine(even, 600.0f, 0.0f, 500.0f) * 0.25f);
}

TEST(LampLight, FluxIsTheirSum)
{
	auto spot = LightOf(0.0f, 0.01f, 0.0f, 1600.0f);
	spot.flags = gmxmap::LightIsSpot;
	spot.normal[0] = 0.5f, spot.normal[2] = -0.8660254f;
	spot.inner = 0.8f, spot.outer = 0.5f;
	auto lamp = LightOf(0.0f, 0.01f, 0.0f, 1600.0f);
	lamp.behind = 0.35f;
	for (const auto& light : {lamp, spot})
	{
		const auto shape = ShapeOf(light, 1.0f, 500.0f);
		// on squares of 8 units
		double ground = 0.0, walls = 0.0;
		float most = 0.0f;
		for (int y = -200; y < 200; ++y)
		{
			for (int x = -200; x < 200; ++x)
			{
				const float ahead = (static_cast<float>(x) + 0.5f) * 8.0f, aside = (static_cast<float>(y) + 0.5f) * 8.0f, here = Shine(shape, ahead, aside, 500.0f);
				most = std::max(most, here);
				ground += here * 64.0;
				walls += here * 64.0 * std::hypot(ahead, aside) / 500.0;
			}
		}
		const auto flux = FluxOf(shape, 500.0f);
		EXPECT_NEAR(flux.ground / ground, 1.0, 0.01);
		EXPECT_NEAR(flux.walls / walls, 1.0, 0.01);
		EXPECT_NEAR(flux.most / most, 1.0, 0.02);
	}
}
