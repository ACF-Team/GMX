#include "gmx/world/lamp_light.h"

#include "gmx/world/keyvalue_text.h"
#include "gmx/world/vmt.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace gmx::world
{
	std::vector<LampLight> ReadLampLights(std::string_view text)
	{
		std::vector<LampLight> lights;
		const auto root = ParseKeyValueTree(text);
		const auto* lamps = root.Child("lamps");
		if (!lamps)
			return lights;
		for (const auto& node : lamps->children)
		{
			const auto* model = node.block ? node.Child("model") : nullptr;
			if (!model || model->value.empty())
				continue;
			LampLight light;
			light.model = Normalized(model->value);
			auto three = [&](std::string_view key) {
				const auto* value = node.Child(key);
				auto numbers = value ? NumbersIn(value->value) : std::vector<double>();
				return numbers.size() >= 3 ? numbers : std::vector<double>();
			};
			if (const auto colour = three("color"); !colour.empty())
			{
				for (std::size_t i = 0; i < 3; ++i)
					light.colour[i] = static_cast<float>(std::pow(std::clamp(colour[i] / 255.0, 0.0, 1.0), 2.2));
			}
			if (const auto offset = three("offset"); !offset.empty())
			{
				for (std::size_t i = 0; i < 3; ++i)
					light.offset[i] = static_cast<float>(std::clamp(offset[i], -8192.0, 8192.0));
			}
			light.offset[2] = std::max(light.offset[2], 8.0f);
			light.brightness = static_cast<float>(std::clamp(node.Number("brightness").value_or(light.brightness), 0.0, 1024.0));
			light.distance = static_cast<float>(std::clamp(node.Number("distance").value_or(light.distance), 16.0, 16384.0));
			light.back = static_cast<float>(std::clamp(node.Number("back").value_or(light.back), 0.0, 1.0));
			light.size = static_cast<float>(std::clamp(node.Number("size").value_or(light.size), 0.0, 1024.0));
			light.above = static_cast<float>(std::clamp(node.Number("above").value_or(light.above), 0.0, 1.0));
			if (const auto* group = node.Child("group"))
				light.group = group->value;
			lights.push_back(std::move(light));
		}
		return lights;
	}

	float LampPool(float ahead, float aside, float high, float distance, float back)
	{
		const float far = ahead * ahead + aside * aside, t = far / (high * high), edge = std::max(1.0f - far / (distance * distance), 0.0f);
		const float front = std::clamp((ahead / std::sqrt(far + high * high) + 0.6f) / 0.7f, 0.0f, 1.0f);
		return std::min(1.0f + t, 8.0f) / ((1.0f + t) * (1.0f + t)) * edge * edge * std::lerp(back, 1.0f, front * front * (3.0f - 2.0f * front));
	}

	LampFlux FluxOf(float high, float distance, float back)
	{
		constexpr int Rings = 256, Ways = 32;
		LampFlux flux;
		const float wide = distance / Rings;
		for (int i = 0; i < Rings; ++i)
		{
			const float away = (static_cast<float>(i) + 0.5f) * wide;
			float light = 0.0f;
			for (int k = 0; k < Ways; ++k)
			{
				const float way = (static_cast<float>(k) + 0.5f) * 2.0f * std::numbers::pi_v<float> / Ways;
				light += LampPool(away * std::cos(way), away * std::sin(way), high, distance, back);
			}
			light *= 2.0f * std::numbers::pi_v<float> * away * wide / Ways;
			flux.ground += light;
			flux.walls += light * away / high;
		}
		return flux;
	}
}
