#include "gmx/world/atmosphere.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace gmx::world
{
	namespace
	{
		/// The part of the way up over which the air ends
		constexpr double TopFade = 0.05;
		/// A layer without any air still needs a logarithm
		constexpr double LeastShare = 1e-12;

		/// 0 to 1, level at both ends. NaN is 0
		double Ease(double t)
		{
			if (!(t > 0.0))
				return 0.0;
			if (t >= 1.0)
				return 1.0;
			return t * t * (3.0 - 2.0 * t);
		}

		/// From 1 to 0 over the last fade before end
		double EaseOut(double at, double end, double fade)
		{
			if (!(at < end))
				return 0.0;
			return fade > 0.0 ? Ease((end - at) / fade) : 1.0;
		}

		math::Vector3d ToLocal(const math::Matrix3x4d& place, const math::Vector3d& position)
		{
			auto from = position - place.Origin();
			return {math::Dot(from, place.Column(0)), math::Dot(from, place.Column(1)), math::Dot(from, place.Column(2))};
		}

		double LocalHeight(const Atmosphere& air, const math::Vector3d& local)
		{
			return (air.shape == AirShape::Planet ? math::Length(local) : local.z) - air.seaLevel;
		}

		double TopPart(const Atmosphere& air, double height)
		{
			return EaseOut(height, air.top, air.top * TopFade);
		}

		double SidePart(const Atmosphere& air, const math::Vector3d& local)
		{
			double part = 1.0;
			if (air.shape == AirShape::Box)
			{
				for (std::size_t i = 0; i < 3; ++i)
				{
					double half = std::abs(air.extents[i]);
					part *= EaseOut(std::abs(local[i]), half, std::min(air.sideFade, half));
				}
			}
			else if (air.shape == AirShape::Island)
			{
				double radius = std::abs(air.extents.x);
				part = EaseOut(math::Length(local), radius, std::min(air.sideFade, radius));
			}
			return part;
		}

		/// A point the curve goes through
		struct Knot
		{
			double height = 0.0;
			double log = 0.0;
			std::optional<double> slope;
			bool there = false;
		};

		Knot KnotOf(const AirLayer& layer)
		{
			double low = std::max(std::min(layer.low, layer.high), 0.0);
			if (!layer.share || !std::isfinite(low) || !std::isfinite(*layer.share))
				return {};
			Knot knot{.height = low, .log = std::log(std::max(*layer.share, LeastShare)), .there = true};
			if (layer.falloff && *layer.falloff > 0.0)
				knot.slope = -1.0 / *layer.falloff;
			return knot;
		}

		/// The highest knot under height, or at it
		Knot Under(const Atmosphere& air, double height, bool orAt)
		{
			Knot found;
			auto offer = [&](const Knot& knot) {
				if (knot.there && (knot.height < height || (orAt && knot.height == height)) && (!found.there || knot.height > found.height))
					found = knot;
			};
			for (const auto& layer : air.layers)
				offer(KnotOf(layer));
			// all of the air is there at sea level, unless a layer has it otherwise
			offer({.height = 0.0, .there = true});
			return found;
		}

		Knot Over(const Atmosphere& air, double height)
		{
			Knot found;
			for (const auto& layer : air.layers)
			{
				auto knot = KnotOf(layer);
				if (knot.there && knot.height > height && (!found.there || knot.height < found.height))
					found = knot;
			}
			return found;
		}

		double SlopeTo(const Knot& a, const Knot& b)
		{
			return (b.log - a.log) / (b.height - a.height);
		}

		/// How the curve goes through a knot: its own way, or the one between those beside it. Never so steep that it
		/// goes past one of them (Fritsch and Carlson)
		double SlopeAt(const Atmosphere& air, const Knot& before, const Knot& knot, const Knot& after)
		{
			double down = before.there ? SlopeTo(before, knot) : 0.0, up = after.there ? SlopeTo(knot, after) : 0.0;
			double slope = air.falloff > 0.0 ? -1.0 / air.falloff : 0.0;
			if (before.there && after.there)
			{
				if (down * up <= 0.0)
					return 0.0;
				double a = knot.height - before.height, b = after.height - knot.height;
				slope = 3.0 * (a + b) / ((2.0 * b + a) / down + (b + 2.0 * a) / up);
			}
			slope = knot.slope.value_or(slope);
			for (const auto& [there, beside] : {std::pair{before.there, down}, std::pair{after.there, up}})
			{
				if (!there)
					continue;
				if (slope * beside <= 0.0)
					return 0.0;
				slope = std::copysign(std::min(std::abs(slope), 3.0 * std::abs(beside)), slope);
			}
			return slope;
		}

		/// The logarithm of the air's share, without what's added
		double CurveAt(const Atmosphere& air, double height)
		{
			auto under = Under(air, height, true);
			auto over = Over(air, height);
			double slope = SlopeAt(air, Under(air, under.height, false), under, over);
			double from = height - under.height;
			if (!over.there)
				return under.log + slope * from;
			double length = over.height - under.height, t = from / length;
			double overSlope = SlopeAt(air, under, over, Over(air, over.height));
			double back = 1.0 - t;
			return (1.0 + 2.0 * t) * back * back * under.log + t * back * back * length * slope + t * t * (3.0 - 2.0 * t) * over.log -
				t * t * back * length * overSlope;
		}

		/// The one that slows things down at a place, its density there, and how far inside any of them it is
		struct Thickest
		{
			const Atmosphere* air = nullptr;
			double density = 0.0;
			double cover = 0.0;
		};

		Thickest ThickestAt(const Heavens& heavens, const math::Vector3d& position)
		{
			Thickest thickest;
			for (const auto& air : heavens.atmospheres)
			{
				if (!air.physical)
					continue;
				auto local = ToLocal(air.place, position);
				double height = LocalHeight(air, local);
				double sides = SidePart(air, local);
				double cover = sides * TopPart(air, height);
				if (!(cover > 0.0))
					continue;
				thickest.cover = std::max(thickest.cover, cover);
				double density = air.density * AirShareAt(air, height) * sides;
				if (density > thickest.density && std::isfinite(density))
				{
					thickest.air = &air;
					thickest.density = density;
				}
			}
			return thickest;
		}
	}

	std::optional<double> StarHeightAt(const Heavens& heavens, const math::Vector3d& position)
	{
		math::Vector3d up{0.0, 0.0, 1.0};
		for (const auto& air : heavens.atmospheres)
		{
			if (air.shape == AirShape::Planet && AirCoverAt(air, position) > 0.0)
				up = math::Normalized(position - air.place.Origin());
		}
		std::optional<double> highest;
		for (const auto& star : heavens.stars)
		{
			const auto toward = math::Normalized(star.position ? *star.position - position : star.direction);
			const double height = std::asin(std::clamp(math::Dot(toward, up), -1.0, 1.0)) * 180.0 / std::numbers::pi;
			highest = std::max(highest.value_or(height), height);
		}
		return highest;
	}

	double HeightIn(const Atmosphere& air, const math::Vector3d& position)
	{
		return LocalHeight(air, ToLocal(air.place, position));
	}

	double LayerPartAt(const AirLayer& layer, double height)
	{
		double low = std::min(layer.low, layer.high), high = std::max(layer.low, layer.high);
		double blend = std::clamp(layer.blend, 0.0, high - low);
		// one from the ground up has nothing under it to fade into
		double in = low <= 0.0 ? 1.0 : blend > 0.0 ? Ease((height - low) / blend + 0.5) : height >= low ? 1.0 : 0.0;
		return in * EaseOut(height, high + blend * 0.5, blend);
	}

	double AirCoverAt(const Atmosphere& air, const math::Vector3d& position)
	{
		auto local = ToLocal(air.place, position);
		return SidePart(air, local) * TopPart(air, LocalHeight(air, local));
	}

	double AirShareAt(const Atmosphere& air, double height)
	{
		height = std::max(height, 0.0);
		double top = TopPart(air, height);
		if (!(top > 0.0))
			return 0.0;
		double share = std::exp(CurveAt(air, height));
		for (const auto& layer : air.layers)
		{
			if (layer.added != 0.0)
				share += layer.added * LayerPartAt(layer, height);
		}
		share *= top;
		return share > 0.0 && std::isfinite(share) ? share : 0.0;
	}

	double AirShareAt(const Atmosphere& air, const math::Vector3d& position)
	{
		auto local = ToLocal(air.place, position);
		double sides = SidePart(air, local);
		return sides > 0.0 ? sides * AirShareAt(air, LocalHeight(air, local)) : 0.0;
	}

	Air AirAt(const Heavens& heavens, const math::Vector3d& position, double physenv)
	{
		double outside = physenv * heavens.outside;
		auto thickest = ThickestAt(heavens, position);
		if (!(thickest.cover > 0.0))
			return {.density = outside};
		Air air{.density = thickest.density * (physenv / UsualAirDensity) + outside * (1.0 - thickest.cover)};
		if (thickest.air)
		{
			air.velocity = thickest.air->velocity + math::Cross(thickest.air->spin, position - thickest.air->place.Origin());
			air.spin = thickest.air->spin;
		}
		return air;
	}

	double AirDensityAt(const Heavens& heavens, const math::Vector3d& position, double physenv)
	{
		return AirAt(heavens, position, physenv).density;
	}

	math::Vector3d AirVelocityAt(const Heavens& heavens, const math::Vector3d& position)
	{
		return AirAt(heavens, position, UsualAirDensity).velocity;
	}

	Atmosphere EarthAtmosphere(double unitsPerMetre)
	{
		const double metre = unitsPerMetre, kilometre = 1000.0 * metre;
		Atmosphere air;
		air.top = 100.0 * kilometre;
		air.falloff = 7.93 * kilometre;
		air.hazeFalloff = 1.2 * kilometre;
		air.lightRadius = 6360.0 * kilometre;
		// The haze is S. Hillaire's, A Scalable and Production Ready Sky and Atmosphere Rendering Technique, 2020, table 1.
		// The gas and ozone are fitted to skies made with the whole spectrum, by day and at dusk
		air.makeup.gas = math::Vector3d{56.0, 112.0, 255.0} * (32.66e-6 / 255.0) / metre;
		air.makeup.haze = math::Vector3d{3.996e-6, 3.996e-6, 3.996e-6} / metre;
		air.makeup.hazeTaken = math::Vector3d{4.40e-6, 4.40e-6, 4.40e-6} / metre;

		// U.S. Standard Atmosphere, 1976, by geometric height: its density over sea level's 1.2250 kg/m^3, and the scale
		// height its temperature and lapse rate give there
		auto layer = [&](double low, double high, double blend, double share, double falloff) {
			AirLayer made;
			made.low = low * kilometre;
			made.high = high * kilometre;
			made.blend = blend * kilometre;
			made.share = share;
			made.falloff = falloff * kilometre;
			return made;
		};
		air.layers = {
			layer(0.0, 12.0, 4.0, 1.0, 10.416),
			layer(12.0, 50.0, 20.0, 2.5464e-1, 6.365),
			layer(50.0, 85.0, 10.0, 8.3827e-4, 8.047),
			layer(85.0, 100.0, 10.0, 6.7098e-6, 6.031),
		};
		// ozone: as much of it over the ground as Hillaire's 30 km high tent, over the whole stratosphere
		air.layers[1].makeup.taken = math::Vector3d{255.0, 184.0, 1.0} * (2.405e-6 / 255.0) * EarthOzoneShare / metre;
		return air;
	}
}
