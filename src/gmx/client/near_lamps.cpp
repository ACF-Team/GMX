#include "gmx/client/near_lamps.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace gmx::client
{
	namespace
	{
		/// Further off than this a lamp's shadows aren't worth a map, in units from the eye
		constexpr double Around = 6400.0;
		/// Seconds a lamp's shadows take to come or go
		constexpr double Fade = 0.5;
		/// How much more a lamp has to light than one that has a map to take its place
		constexpr double Better = 1.4;
		/// Frames until what stands still is drawn again though nothing said it changed
		constexpr std::uint64_t StillLasts = 240;
		constexpr unsigned MostWait = 8;
		/// Seconds
		constexpr double Lag = 1.0 / 30.0;
	}

	NearLamps::NearLamps(std::shared_ptr<const LightAbove::Lamps> lamps) : lamps_(std::move(lamps)) {}

	math::Vector3d NearLamps::LightOf(unsigned lamp) const
	{
		const auto& at = lamps_->lamps[lamp];
		return {at.x, at.y, at.foot + HighOf(lamp)};
	}

	const GmxLampKind& NearLamps::KindOf(unsigned lamp) const
	{
		return lamps_->kinds[lamps_->lamps[lamp].what & 0xFFFFu];
	}

	const LightAbove::Lamps::Head& NearLamps::HeadOf(unsigned lamp) const
	{
		return lamps_->heads[lamps_->headOf[lamps_->lamps[lamp].what & 0xFFFFu]];
	}

	float NearLamps::HighOf(unsigned lamp) const
	{
		return static_cast<float>(lamps_->lamps[lamp].more & 0xFFFFu) * 0.25f;
	}

	float NearLamps::ReachOf(unsigned lamp) const
	{
		const float end = KindOf(lamp).fadeTo, high = HighOf(lamp);
		return std::sqrt(std::max(end * end - high * high, 0.0f));
	}

	double NearLamps::FrontOf(unsigned lamp) const
	{
		return static_cast<double>(lamps_->lamps[lamp].more >> 16) * 2.0 * std::numbers::pi / 65536.0;
	}

	void NearLamps::Choose(const math::Vector3d& eye, std::span<const GmxLampAmount> amounts, std::size_t count, double seconds)
	{
		now_ += seconds;
		struct Found
		{
			double worth;
			unsigned lamp;
		};
		std::vector<Found> found;
		const auto& cells = lamps_->cells;
		auto cell = std::ranges::partition_point(cells, [&](const GmxLampCell& c) { return c.high[1] < eye.y - Around; });
		for (; cell != cells.end() && cell->low[1] <= eye.y + Around; ++cell)
		{
			if (cell->high[0] < eye.x - Around || cell->low[0] > eye.x + Around)
				continue;
			for (unsigned i = cell->first; i < cell->first + cell->count; ++i)
			{
				const auto& lamp = lamps_->lamps[i];
				// lamps.vert's
				const auto amount = AmountOf(lamp, amounts);
				if ((static_cast<float>(lamp.what >> 16) + 0.5f) / 65536.0f >= amount.lit)
					continue;
				const auto& kind = KindOf(i);
				const double away = math::Length(math::Vector3d{lamp.x, lamp.y, lamp.foot} - eye);
				if (away >= Around)
					continue;
				// what it lights, as big as it's seen. Inside of that it's all round
				const double from = away + HighOf(i), bright = (0.2126 * kind.light[0] + 0.7152 * kind.light[1] + 0.0722 * kind.light[2]) * amount.bright;
				double worth = bright * kind.flux / (from * from);
				if (std::ranges::any_of(places_, [i](const Place& place) { return place.lamp == i && place.stays; }))
					worth *= Better;
				found.push_back({worth, i});
			}
		}
		count = std::min({count, Most, found.size()});
		std::ranges::partial_sort(found, found.begin() + static_cast<std::ptrdiff_t>(count), std::ranges::greater{}, &Found::worth);
		found.resize(count);
		const auto change = static_cast<float>(seconds / Fade);
		for (auto& place : places_)
		{
			if (!place.lamp)
				continue;
			const auto at = std::ranges::find(found, *place.lamp, &Found::lamp);
			place.stays = at != found.end();
			if (place.stays)
			{
				place.worth = at->worth;
				found.erase(at);
			}
			// nothing's known about what's in its way until its map is there
			place.shows = std::clamp(place.shows + (place.stays && place.still ? change : -change), 0.0f, 1.0f);
			if (!place.stays && place.shows <= 0.0f)
				place = {};
		}
		for (const auto& next : found)
		{
			const auto free = std::ranges::find_if(places_, [](const Place& place) { return !place.lamp; });
			if (free == places_.end())
				break;
			free->lamp = next.lamp;
			free->stays = true;
			free->worth = next.worth;
		}
	}

	std::vector<std::size_t> NearLamps::StillToDraw(std::uint64_t frame, std::uint64_t world, std::size_t most) const
	{
		std::vector<std::size_t> maps;
		for (std::size_t i = 0; i < Most; ++i)
		{
			const auto& place = places_[i];
			if (place.stays && (!place.still || place.world != world || frame >= *place.still + StillLasts))
				maps.push_back(i);
		}
		std::ranges::stable_sort(maps, {}, [&](std::size_t i) { return places_[i].still.value_or(0); });
		maps.resize(std::min(maps.size(), most));
		return maps;
	}

	void NearLamps::StillDrawn(std::size_t map, std::uint64_t frame, std::uint64_t world)
	{
		auto& place = places_[map];
		place.still = frame;
		place.world = world;
		// what moves isn't in it any more
		place.wait = 1;
		place.moved = 0;
	}

	std::vector<std::size_t> NearLamps::MovesToDraw(std::uint64_t frame, std::size_t most, const std::function<bool(const math::Vector3d& light, double around)>& seen) const
	{
		std::vector<std::size_t> maps;
		for (std::size_t i = 0; i < Most; ++i)
		{
			const auto& place = places_[i];
			if (place.lamp && place.still && frame >= place.moved + place.wait && seen(LightOf(*place.lamp), ReachOf(*place.lamp)))
				maps.push_back(i);
		}
		std::ranges::stable_sort(maps, std::ranges::greater{}, [&](std::size_t i) { return std::pair(CantWait(i), std::sqrt(places_[i].worth) * static_cast<double>(frame - places_[i].moved)); });
		maps.resize(std::min(maps.size(), most));
		return maps;
	}

	void NearLamps::MovesDrawn(std::size_t map, std::uint64_t frame, std::uint64_t movers)
	{
		auto& place = places_[map];
		place.wait = movers == place.movers ? std::min(place.wait * 2, MostWait) : 1;
		place.movers = movers;
		place.moved = frame;
		place.movedAt = now_;
	}

	bool NearLamps::CantWait(std::size_t map) const
	{
		const auto more = std::ranges::count_if(places_, [&](const Place& place) { return place.lamp && place.worth > places_[map].worth; });
		return more < 2 && now_ >= places_[map].movedAt + Lag;
	}
}
