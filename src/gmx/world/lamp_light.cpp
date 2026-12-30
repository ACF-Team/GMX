#include "gmx/world/lamp_light.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace gmx::world
{
	namespace
	{
		/// Light on the ground that doesn't show on a screen, half of one in 255 there
		constexpr float Faint = 0.5f / 255.0f / 12.92f;

		float Falloff(const LampShape& shape, float away)
		{
			const float at = std::min(away, shape.cap);
			return 1.0f / std::max(shape.constant + at * (shape.linear + at * shape.quadratic), 1e-6f);
		}
	}

	LampShape ShapeOf(const gmxmap::Light& light, float scale, float high)
	{
		LampShape shape;
		shape.constant = light.constant;
		shape.linear = light.linear / scale;
		shape.quadratic = light.quadratic / (scale * scale);
		if (shape.quadratic < 0.0f && shape.linear > 0.0f)
			shape.cap = std::min(shape.linear / (-2.0f * shape.quadratic), LampReach);
		const float brightest = std::max({light.color[0], light.color[1], light.color[2]});
		float shows = high, end = std::max(LampReach, high * 2.0f);
		while (end - shows > 1.0f)
		{
			const float at = (shows + end) * 0.5f;
			(brightest * high / at * Falloff(shape, at) > Faint ? shows : end) = at;
		}
		// one with a distance fades over the second half of it
		const bool ends = light.distance > 0.0f && light.distance * scale < end;
		shape.fadeTo = ends ? light.distance * scale : end;
		shape.fadeFrom = shape.fadeTo * (ends ? 0.5f : 0.8f);
		if (light.fadeTo > light.fadeFrom && light.fadeFrom >= 0.0f)
		{
			const float to = light.fadeTo * scale;
			shape.fadeTo = std::min(to, end);
			shape.fadeFrom = to > end ? std::min(light.fadeFrom * scale, end * 0.8f) : light.fadeFrom * scale;
		}
		shape.fadeTo = std::max(shape.fadeTo, 1.0f);
		shape.fadeFrom = std::min(shape.fadeFrom, shape.fadeTo * 0.999f);
		const float front = std::hypot(light.normal[0], light.normal[1]);
		if (light.flags & gmxmap::LightIsSpot)
		{
			shape.inner = std::clamp(light.inner, -1.0f, 1.0f);
			shape.outer = std::clamp(light.outer, -1.0f, shape.inner);
			shape.exponent = light.exponent > 0.0f ? light.exponent : 1.0f;
			shape.ahead = front;
			shape.down = -light.normal[2];
		}
		shape.behind = std::clamp(light.behind, 0.0f, 1.0f);
		return shape;
	}

	float Shine(const LampShape& shape, float ahead, float aside, float high)
	{
		const float d = std::sqrt(ahead * ahead + aside * aside + high * high), front = ahead / d;
		const float left = std::clamp((shape.fadeTo - d) / (shape.fadeTo - shape.fadeFrom), 0.0f, 1.0f);
		const float side = std::clamp((front + 0.6f) / 0.7f, 0.0f, 1.0f);
		float light = high / d * Falloff(shape, d) * left * left * left * (left * (left * 6.0f - 15.0f) + 10.0f) * std::lerp(shape.behind, 1.0f, side * side * (3.0f - 2.0f * side));
		if (shape.outer > -1.5f)
		{
			const float cone = std::max(front * shape.ahead + high / d * shape.down, 0.0f);
			light *= cone * std::pow(std::clamp((cone - shape.outer) / std::max(shape.inner - shape.outer, 1e-4f), 0.0f, 1.0f), shape.exponent);
		}
		return light;
	}

	LampFlux FluxOf(const LampShape& shape, float high)
	{
		constexpr int Rings = 96, Ways = 24;
		LampFlux flux;
		// as finely as its light changes: by how far to the side it goes, over how high it is
		const float reach = std::sqrt(std::max(shape.fadeTo * shape.fadeTo - high * high, 0.0f)), most = std::asinh(reach / high) / Rings;
		for (int i = 0; i < Rings; ++i)
		{
			const float from = high * std::sinh(static_cast<float>(i) * most), to = high * std::sinh(static_cast<float>(i + 1) * most), away = (from + to) * 0.5f;
			float light = 0.0f;
			for (int k = 0; k < Ways; ++k)
			{
				const float way = (static_cast<float>(k) + 0.5f) * 2.0f * std::numbers::pi_v<float> / Ways, here = Shine(shape, away * std::cos(way), away * std::sin(way), high);
				light += here / Ways;
				flux.most = std::max(flux.most, here);
			}
			light *= std::numbers::pi_v<float> * (to - from) * (to + from);
			flux.ground += light;
			flux.walls += light * away / high;
		}
		return flux;
	}
}
