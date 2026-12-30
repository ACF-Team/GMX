#include "gmx/client/lamps.h"

#include "gmx/client/draw_host.h"
#include "gmx/client/game_files.h"
#include "gmx/client/render_thread.h"
#include "gmx/log.h"
#include "gmx/world/lamp_light.h"

#include "gmxmap.h"
#include "shaderapi/gmx_shaderapi.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <numbers>
#include <string>
#include <utility>
#include <vector>

namespace gmx::client
{
	namespace
	{
		constexpr std::size_t MostKinds = 256;
		/// How far a view goes in a frame and is still the same one
		constexpr double NearView = 8192.0;

		struct List
		{
			std::vector<GmxLampKind> kinds;
			std::vector<GmxLamp> lamps;
			std::vector<GmxLampCell> cells;
		};

		GmxLampKind KindOf(const world::LampLight& light, float scale)
		{
			GmxLampKind kind{};
			for (int i = 0; i < 3; ++i)
				kind.light[i] = light.colour[static_cast<std::size_t>(i)] * light.brightness;
			kind.high = light.offset[2] * scale;
			kind.reach = light.distance * scale;
			const auto flux = world::FluxOf(kind.high, kind.reach, light.back);
			kind.flux = flux.ground;
			kind.wallFlux = flux.walls;
			kind.back = light.back;
			return kind;
		}

		/// The same for a place every time, spread evenly
		unsigned NumberOf(double x, double y)
		{
			auto n = static_cast<std::uint32_t>(static_cast<std::int64_t>(x)) * 0x9E3779B1u ^ static_cast<std::uint32_t>(static_cast<std::int64_t>(y)) * 0x85EBCA77u;
			n = (n ^ n >> 15) * 0x2C1B3C6Du;
			return (n ^ n >> 13) >> 16;
		}

		List ListOf(const level::Level& level, const std::vector<world::LampLight>& lights)
		{
			// by foliage model, null for what's no lamp
			std::vector<const world::LampLight*> lightOf(level.foliageModels.size());
			for (std::size_t m = 0; m < lightOf.size(); ++m)
			{
				const auto model = Normalized(level.String(level.models[level.foliageModels[m].model].name));
				for (const auto& light : lights)
				{
					if (light.model == model)
						lightOf[m] = &light;
				}
			}
			List list;
			std::map<std::pair<unsigned, unsigned>, unsigned> kindOf;
			// a lamp can be over the square beside its post's
			struct Placed
			{
				std::int64_t row, column;
				GmxLamp lamp;
			};
			std::vector<Placed> placed;
			for (const auto& cell : level.foliageCells)
			{
				for (std::uint32_t i = 0; i < cell.count; ++i)
				{
					const auto& plant = level.foliage[cell.first + i];
					const auto* light = plant.model < lightOf.size() ? lightOf[plant.model] : nullptr;
					if (!light)
						continue;
					const float scale = gmxmap::FoliageScale(plant);
					const auto key = std::pair(static_cast<unsigned>(plant.model), static_cast<unsigned>(plant.size));
					auto kind = kindOf.find(key);
					if (kind == kindOf.end())
					{
						if (list.kinds.size() == MostKinds)
							continue;
						kind = kindOf.emplace(key, static_cast<unsigned>(list.kinds.size())).first;
						list.kinds.push_back(KindOf(*light, scale));
					}
					double at[3];
					gmxmap::FoliageOrigin(cell, plant, at);
					const double yaw = gmxmap::FoliageYaw(plant) * std::numbers::pi / 180.0, c = std::cos(yaw), s = std::sin(yaw);
					const double x = at[0] + (light->offset[0] * c - light->offset[1] * s) * scale, y = at[1] + (light->offset[0] * s + light->offset[1] * c) * scale;
					placed.push_back({static_cast<std::int64_t>(std::floor(y / gmxmap::FoliageCellSize)), static_cast<std::int64_t>(std::floor(x / gmxmap::FoliageCellSize)),
						{static_cast<float>(x), static_cast<float>(y), static_cast<float>(at[2]), kind->second | NumberOf(x, y) << 8 | static_cast<unsigned>(plant.turn) << 25}});
				}
			}
			auto square = [](const Placed& at) { return std::pair(at.row, at.column); };
			std::ranges::stable_sort(placed, {}, square);
			list.lamps.reserve(placed.size());
			for (std::size_t i = 0; i < placed.size(); ++i)
			{
				if (i == 0 || square(placed[i]) != square(placed[i - 1]))
				{
					const double x = static_cast<double>(placed[i].column) * gmxmap::FoliageCellSize, y = static_cast<double>(placed[i].row) * gmxmap::FoliageCellSize;
					list.cells.push_back({{x, y}, {x + gmxmap::FoliageCellSize, y + gmxmap::FoliageCellSize}, static_cast<unsigned>(i), 0});
				}
				++list.cells.back().count;
				list.lamps.push_back(placed[i].lamp);
			}
			return list;
		}

		void Give(List list)
		{
			QueueOnRenderThread([list = std::move(list)] {
				if (auto* api = HostNow().ShaderApi())
				{
					api->SetLampList(list.kinds.data(), static_cast<int>(list.kinds.size()), list.lamps.data(), static_cast<int>(list.lamps.size()), list.cells.data(),
						static_cast<int>(list.cells.size()));
				}
			});
		}
	}

	std::unique_ptr<Lamps> Lamps::Of(const level::Level& level)
	{
		if (level.foliage.empty() || !HostNow().ShaderApi())
			return nullptr;
		const auto file = ReadGameFile("maps/" + level.name + "_lamps.txt");
		if (!file)
			return nullptr;
		const auto lights = world::ReadLampLights({reinterpret_cast<const char*>(file->data()), file->size()});
		auto list = ListOf(level, lights);
		if (list.lamps.empty())
			return nullptr;
		Log::Info("map {}: {} lamp posts light it", level.name, list.lamps.size());
		Give(std::move(list));
		return std::unique_ptr<Lamps>(new Lamps);
	}

	Lamps::~Lamps()
	{
		Give({});
	}

	Lamps::Lighting::Lighting(Lamps* lamps, const math::Vector3d& eye, const math::Vector3d& frame, float unit, std::uint64_t frameCount, bool water)
	{
		const float amount = lamps ? HostNow().LampAmount() : 0.0f;
		if (amount <= 0.0f)
			return;
		// a camera far off has the wider squares of the player's
		const bool moves = !water && (!lamps->seen_ || std::hypot(eye.x - lamps->eye_.x, eye.y - lamps->eye_.y) < NearView || frameCount > *lamps->seen_ + 1);
		if (moves)
		{
			lamps->eye_ = eye;
			lamps->seen_ = frameCount;
		}
		const GmxLampView view{{eye.x, eye.y, eye.z}, {frame.x, frame.y, frame.z}, unit, amount, moves};
		set_ = QueueOnRenderThread([view] { HostNow().ShaderApi()->SetLamps(&view); });
	}

	Lamps::Lighting::~Lighting()
	{
		if (set_)
			QueueOnRenderThread([] { HostNow().ShaderApi()->SetLamps(nullptr); });
	}
}
