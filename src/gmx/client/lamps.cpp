#include "gmx/client/lamps.h"

#include "gmx/level/level_trace.h"
#include "gmx/log.h"
#include "gmx/world/lamp_light.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <numbers>
#include <tuple>
#include <vector>

namespace gmx::client
{
	namespace
	{
		constexpr std::size_t MostKinds = 65536;
		/// What lamps in the world stand over
		constexpr std::uint32_t Ground = gmxmap::ContentsSolid | gmxmap::ContentsWindow | gmxmap::ContentsGrate;
		/// Over nothing, or higher than its light goes, a lamp is as if this much of how far that goes were under it
		constexpr float OverNothing = 0.6f;
		constexpr float LeastHigh = 8.0f, MostHigh = 16383.0f;
		/// What a lamp's strength is told by, in units away
		constexpr float Near = 500.0f;

		/// The same for a place every time, spread evenly
		unsigned NumberOf(double x, double y)
		{
			auto n = static_cast<std::uint32_t>(static_cast<std::int64_t>(x)) * 0x9E3779B1u ^ static_cast<std::uint32_t>(static_cast<std::int64_t>(y)) * 0x85EBCA77u;
			n = (n ^ n >> 15) * 0x2C1B3C6Du;
			return (n ^ n >> 13) >> 16;
		}

		class List
		{
		public:
			List(const level::Level& level, const LightSwitches& switches) : level_(level), switches_(switches) {}

			/// size: a plant's, whose scale that is. turn: which way its front is, in radians
			void Add(std::uint32_t record, unsigned size, float scale, double x, double y, double foot, float high, double turn)
			{
				const auto& light = level_.lights[record];
				if (std::ranges::none_of(light.color, [](float part) { return part > 0.0f; }))
					return;
				high = std::clamp(high, LeastHigh, MostHigh);
				// what a kind of them gives together goes by about how high they are
				const auto key = std::tuple(record, size, std::lround(std::log2(high) * 8.0f));
				auto kind = kindOf_.find(key);
				if (kind == kindOf_.end())
				{
					if (list_.kinds.size() == MostKinds)
					{
						full_ = true;
						return;
					}
					kind = kindOf_.emplace(key, static_cast<unsigned>(list_.kinds.size())).first;
					AddKind(light, record, size, scale, high);
				}
				const auto& shape = list_.kinds[kind->second];
				const double way = turn + std::atan2(light.normal[1], light.normal[0]), share = way / (2.0 * std::numbers::pi);
				placed_.push_back({static_cast<std::int64_t>(std::floor(y / gmxmap::FoliageCellSize)), static_cast<std::int64_t>(std::floor(x / gmxmap::FoliageCellSize)),
					std::sqrt(std::max(shape.fadeTo * shape.fadeTo - high * high, 0.0f)),
					{static_cast<float>(x), static_cast<float>(y), static_cast<float>(foot), kind->second | NumberOf(x, y) << 16,
						static_cast<unsigned>(std::lround(high * 4.0f)) | (static_cast<unsigned>(std::lround((share - std::floor(share)) * 65536.0)) & 0xFFFFu) << 16}});
			}

			LightAbove::Lamps Take()
			{
				auto square = [](const Placed& at) { return std::pair(at.row, at.column); };
				std::ranges::stable_sort(placed_, {}, square);
				list_.lamps.reserve(placed_.size());
				for (std::size_t i = 0; i < placed_.size(); ++i)
				{
					if (i == 0 || square(placed_[i]) != square(placed_[i - 1]))
					{
						const double x = static_cast<double>(placed_[i].column) * gmxmap::FoliageCellSize, y = static_cast<double>(placed_[i].row) * gmxmap::FoliageCellSize;
						list_.cells.push_back({{x, y}, {x + gmxmap::FoliageCellSize, y + gmxmap::FoliageCellSize}, static_cast<unsigned>(i), 0, 0.0f});
					}
					auto& cell = list_.cells.back();
					++cell.count;
					cell.reach = std::max(cell.reach, placed_[i].reach);
					list_.lamps.push_back(placed_[i].lamp);
				}
				if (full_)
					Log::Warning("map {}: it has over {} kinds of lights, the rest are dark", level_.name, MostKinds);
				return std::move(list_);
			}

		private:
			/// One lamp and the square it's in, which can be the one beside its post's
			struct Placed
			{
				std::int64_t row, column;
				float reach;
				GmxLamp lamp;
			};

			void AddKind(const gmxmap::Light& light, std::uint32_t record, unsigned size, float scale, float high)
			{
				const auto shape = world::ShapeOf(light, scale, high);
				const auto flux = world::FluxOf(shape, high);
				GmxLampKind kind{{light.color[0], light.color[1], light.color[2]}, shape.constant, shape.linear, shape.quadratic, shape.cap, shape.fadeFrom, shape.fadeTo, shape.inner, shape.outer,
					shape.exponent, shape.ahead, shape.down, shape.behind, flux.ground, flux.walls, flux.most * (0.2126f * light.color[0] + 0.7152f * light.color[1] + 0.0722f * light.color[2])};
				list_.kinds.push_back(kind);
				list_.switches.push_back(switches_.Of(record));
				const auto [head, added] = headOf_.try_emplace({record, size}, static_cast<unsigned>(list_.heads.size()));
				list_.headOf.push_back(head->second);
				if (!added)
					return;
				const float most = std::max({light.color[0], light.color[1], light.color[2]}), away = std::min(Near, shape.cap);
				list_.heads.push_back({{light.color[0] / most, light.color[1] / most, light.color[2] / most}, light.size * scale, light.above,
					most / std::max(shape.constant + away * (shape.linear + away * shape.quadratic), 1e-6f), switches_.Of(record)});
			}

			const level::Level& level_;
			const LightSwitches& switches_;
			LightAbove::Lamps list_;
			std::map<std::tuple<std::uint32_t, unsigned, long>, unsigned> kindOf_;
			std::map<std::pair<std::uint32_t, unsigned>, unsigned> headOf_;
			std::vector<Placed> placed_;
			bool full_ = false;
		};

		void AddInWorld(List& list, const level::Level& level, const gmxmap::LightPlace& place)
		{
			const auto& light = level.lights[place.light];
			const math::Vector3d at{place.origin[0], place.origin[1], place.origin[2]};
			const auto under = level::Trace(level, at, {0.0, 0.0, -static_cast<double>(world::LampReach)}, {}, Ground);
			float high = static_cast<float>(under.fraction) * world::LampReach;
			const float goes = world::ShapeOf(light, 1.0f, std::clamp(high, LeastHigh, MostHigh)).fadeTo;
			if (under.fraction >= 1.0 || under.startSolid || high >= goes)
				high = goes * OverNothing;
			list.Add(place.light, gmxmap::FoliageSizes, 1.0f, at.x, at.y, at.z - high, high, 0.0);
		}
	}

	LightAbove::Lamps LampsOf(const level::Level& level, const LightSwitches& switches)
	{
		List list(level, switches);
		std::vector<std::vector<const gmxmap::LightPlace*>> onModel(level.foliageModels.size());
		for (const auto& place : level.lightPlaces)
		{
			if (place.on == gmxmap::LightInWorld)
				AddInWorld(list, level, place);
			else if (place.on == gmxmap::LightOnFoliage)
				onModel[place.index].push_back(&place);
		}
		for (const auto& cell : level.foliageCells)
		{
			for (std::uint32_t i = 0; i < cell.count; ++i)
			{
				const auto& plant = level.foliage[cell.first + i];
				if (onModel[plant.model].empty())
					continue;
				const float scale = gmxmap::FoliageScale(plant);
				const double yaw = gmxmap::FoliageYaw(plant) * std::numbers::pi / 180.0, c = std::cos(yaw), s = std::sin(yaw);
				double foot[3];
				gmxmap::FoliageOrigin(cell, plant, foot);
				for (const auto* place : onModel[plant.model])
				{
					const double x = foot[0] + (place->origin[0] * c - place->origin[1] * s) * scale, y = foot[1] + (place->origin[0] * s + place->origin[1] * c) * scale;
					list.Add(place->light, static_cast<unsigned>(plant.size), scale, x, y, foot[2], static_cast<float>(place->origin[2]) * scale, yaw);
				}
			}
		}
		auto lamps = list.Take();
		lamps.streets = !level.sweeps.Empty() && std::ranges::any_of(onModel, [](const auto& places) { return !places.empty(); });
		if (!lamps.lamps.empty())
			Log::Info("map {}: {} lamps light it, {} kinds of them", level.name, lamps.lamps.size(), lamps.kinds.size());
		return lamps;
	}
}
