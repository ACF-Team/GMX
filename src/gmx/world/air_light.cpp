#include "gmx/world/air_light.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <numbers>

namespace gmx::world
{
	namespace
	{
		using math::Vector3d;

		constexpr double Pi = std::numbers::pi;
		constexpr std::size_t ThroughWays = 64, ThroughHeights = 24;
		constexpr std::size_t AgainWays = 48, AgainHeights = 10;
		/// What the ground gives back of the light on it, for what comes up into the air again
		constexpr double GroundShare = 0.2;
		constexpr double LeastAgain = 1e-14;

		Vector3d Times(const Vector3d& a, const Vector3d& b) { return {a.x * b.x, a.y * b.y, a.z * b.z}; }
		Vector3d Exp(const Vector3d& v) { return {std::exp(v.x), std::exp(v.y), std::exp(v.z)}; }

		/// Where step i of n starts from 0 to end: closer together near low
		double StepAt(int i, int n, double end, double low)
		{
			const double a = std::sqrt(low), b = std::sqrt(std::max(end - low, 0.0));
			const double s = static_cast<double>(i) / n * (a + b) - a;
			return std::clamp(low + s * std::abs(s), 0.0, end);
		}

		/// A way's place in a table, more of them near the horizon
		double PlaceOf(double up) { return 0.5 + 0.5 * std::copysign(std::sqrt(std::min(std::abs(up), 1.0)), up); }
		double UpAt(double place)
		{
			const double side = place * 2.0 - 1.0;
			return side * std::abs(side);
		}

		/// x and y from 0 to 1
		Vector3d Between(const std::vector<Vector3d>& table, std::size_t width, double x, double y)
		{
			const std::size_t height = table.size() / width;
			const double fx = std::clamp(x, 0.0, 1.0) * static_cast<double>(width - 1), fy = std::clamp(y, 0.0, 1.0) * static_cast<double>(height - 1);
			const auto ix = std::min(static_cast<std::size_t>(fx), width - 2), iy = std::min(static_cast<std::size_t>(fy), height - 2);
			const double tx = fx - static_cast<double>(ix), ty = fy - static_cast<double>(iy);
			const auto* row = &table[iy * width + ix];
			return (row[0] * (1.0 - tx) + row[1] * tx) * (1.0 - ty) + (row[width] * (1.0 - tx) + row[width + 1] * tx) * ty;
		}

		double GasPhase(double c) { return 3.0 / (16.0 * Pi) * (1.0 + c * c); }
		/// Cornette and Shanks
		double HazePhase(double c, double g)
		{
			const double d = std::max(1.0 + g * g - 2.0 * g * c, 1e-4);
			return 3.0 / (8.0 * Pi) * (1.0 - g * g) / (2.0 + g * g) * (1.0 + c * c) / (d * std::sqrt(d));
		}
		/// For red, green and blue
		Vector3d HazePhase(double c, double g, double blue)
		{
			if (blue == 0.0)
				return Vector3d{1.0, 1.0, 1.0} * HazePhase(c, g);
			return {HazePhase(c, std::clamp(g - blue * 0.5, -0.98, 0.98)), HazePhase(c, g), HazePhase(c, std::clamp(g + blue * 0.5, -0.98, 0.98))};
		}

		class Hash
		{
		public:
			void Add(double v)
			{
				std::uint64_t bits;
				std::memcpy(&bits, &v, sizeof(bits));
				value_ = (value_ ^ bits) * 0x100000001b3ull;
				value_ ^= value_ >> 29;
			}
			void Add(const Vector3d& v)
			{
				Add(v.x);
				Add(v.y);
				Add(v.z);
			}
			void Add(const AirMakeup& makeup)
			{
				Add(makeup.gas);
				Add(makeup.haze);
				Add(makeup.hazeTaken);
				Add(makeup.taken);
				Add(makeup.hazeForward);
				Add(makeup.hazeBlue);
			}
			std::uint64_t Value() const { return value_ ? value_ : 1; }

		private:
			std::uint64_t value_ = 0xcbf29ce484222325ull;
		};

		/// A ray through a round atmosphere
		struct Ray
		{
			double r, h, up, end, low;
			bool lands = false;

			Ray(double radius, double top, double height, double way, bool ground) : r(radius + height), h(height), up(way)
			{
				const double b = r * up;
				end = std::max(0.0, -b + std::sqrt(std::max(b * b + (top - h) * (top + h + 2.0 * radius), 0.0)));
				const double under = b * b - h * (h + 2.0 * radius);
				if (ground && up < 0.0 && under >= 0.0)
				{
					end = h * (h + 2.0 * radius) / (-b + std::sqrt(under));
					lands = true;
				}
				low = std::clamp(-b, 0.0, end);
			}
			double HeightAt(double t) const
			{
				const double more = (2.0 * r * up + t) * t;
				return std::max(h + more / (r + std::sqrt(std::max(r * r + more, 0.0))), 0.0);
			}
		};
	}

	AirAtHeight AirMakeupAt(const Atmosphere& air, double height)
	{
		AirAtHeight at;
		if (!(height < air.top))
			return at;
		height = std::max(height, 0.0);
		const double share = AirShareAt(air, height);
		// it ends with the air
		const double end = std::clamp((air.top - height) / (air.top * 0.05), 0.0, 1.0), ending = end * end * (3.0 - 2.0 * end);
		const double haze = air.hazeFalloff > 0.0 ? std::exp(-height / air.hazeFalloff) * ending : 0.0;
		at.gas = air.makeup.gas * share;
		at.haze = air.makeup.haze * haze;
		auto taken = air.makeup.hazeTaken * haze + air.makeup.taken * ending;
		double weight = at.haze.y, forward = air.makeup.hazeForward * weight;
		for (const auto& layer : air.layers)
		{
			const double part = LayerPartAt(layer, height) * ending;
			if (part <= 0.0)
				continue;
			at.gas += layer.makeup.gas * part;
			at.haze += layer.makeup.haze * part;
			taken += (layer.makeup.hazeTaken + layer.makeup.taken) * part;
			weight += layer.makeup.haze.y * part;
			forward += layer.makeup.hazeForward * layer.makeup.haze.y * part;
		}
		at.hazeForward = std::clamp(weight > 0.0 ? forward / weight : air.makeup.hazeForward, -0.98, 0.98);
		at.hazeBlue = air.makeup.hazeBlue;
		at.lost = at.gas + at.haze + taken;
		return at;
	}

	double LightRadiusOf(const Atmosphere& air)
	{
		if (air.shape == AirShape::Planet)
			return std::max(air.seaLevel, air.top * 0.01);
		// as good as flat
		if (!air.lightSpherical)
			return air.top * 1000.0;
		return air.lightRadius > 0.0 ? air.lightRadius : air.top * 63.6;
	}

	std::uint64_t AirLight::VersionOf(const Atmosphere& air)
	{
		Hash hash;
		hash.Add(air.top);
		hash.Add(LightRadiusOf(air));
		hash.Add(air.falloff);
		hash.Add(air.hazeFalloff);
		hash.Add(air.makeup);
		for (const auto& layer : air.layers)
		{
			hash.Add(layer.low);
			hash.Add(layer.high);
			hash.Add(layer.blend);
			hash.Add(layer.share.value_or(-1.0));
			hash.Add(layer.falloff.value_or(-1.0));
			hash.Add(layer.added);
			hash.Add(layer.makeup);
		}
		return hash.Value();
	}

	AirLight::AirLight(const Atmosphere& air) : version_(VersionOf(air)), top_(air.top), radius_(LightRadiusOf(air))
	{
		for (std::size_t i = 0; i < Heights; ++i)
		{
			const double t = static_cast<double>(i) / (Heights - 1);
			air_[i] = AirMakeupAt(air, top_ * t * t);
		}
		MakeThrough();
		MakeAgain();
	}

	AirAtHeight AirLight::At(double height) const
	{
		const double at = std::sqrt(std::clamp(height / top_, 0.0, 1.0)) * (Heights - 1);
		const auto i = std::min(static_cast<std::size_t>(at), Heights - 2);
		const double t = at - static_cast<double>(i);
		const auto& a = air_[i];
		const auto& b = air_[i + 1];
		return {a.gas + (b.gas - a.gas) * t, a.haze + (b.haze - a.haze) * t, a.lost + (b.lost - a.lost) * t, a.hazeForward + (b.hazeForward - a.hazeForward) * t,
			a.hazeBlue + (b.hazeBlue - a.hazeBlue) * t};
	}

	double AirLight::HorizonAt(double height) const
	{
		height = std::max(height, 0.0);
		return -std::sqrt(height * (height + 2.0 * radius_)) / (radius_ + height);
	}

	Vector3d AirLight::Lost(double height, double up) const
	{
		constexpr int Steps = 32;
		const Ray ray(radius_, top_, height, std::max(up, HorizonAt(height)), false);
		Vector3d lost;
		double t = 0.0;
		for (int i = 0; i < Steps; ++i)
		{
			const double next = StepAt(i + 1, Steps, ray.end, ray.low);
			lost += At(ray.HeightAt(0.5 * (t + next))).lost * (next - t);
			t = next;
		}
		return lost;
	}

	Vector3d AirLight::Through(double height, double up, double size) const
	{
		height = std::max(height, 0.0);
		if (height > top_)
		{
			// down to where the light comes into the air
			const double r = radius_ + height, b = r * up, d = b * b - (height - top_) * (height + top_ + 2.0 * radius_);
			if (d < 0.0 || b > 0.0)
				return {1.0, 1.0, 1.0};
			up = (b + (-b - std::sqrt(d))) / (radius_ + top_);
			height = top_;
		}
		const double t = std::clamp((up - HorizonAt(height)) / (2.0 * std::max(size, 1e-6)) + 0.5, 0.0, 1.0);
		if (t <= 0.0)
			return {};
		return Exp(-Lost(height, up)) * (t * t * (3.0 - 2.0 * t));
	}

	void AirLight::MakeThrough()
	{
		through_.resize(ThroughWays * ThroughHeights);
		for (std::size_t y = 0; y < ThroughHeights; ++y)
		{
			const double t = static_cast<double>(y) / (ThroughHeights - 1), height = top_ * t * t, horizon = HorizonAt(height);
			for (std::size_t x = 0; x < ThroughWays; ++x)
			{
				const double s = static_cast<double>(x) / (ThroughWays - 1);
				through_[y * ThroughWays + x] = Exp(-Lost(height, horizon + s * s * (1.0 - horizon)));
			}
		}
	}

	Vector3d AirLight::ThroughKept(double height, double up) const
	{
		const double horizon = HorizonAt(height), over = up - horizon;
		if (over <= 0.0)
			return {};
		const double t = std::min(over / 0.01, 1.0);
		return Between(through_, ThroughWays, std::sqrt(over / (1.0 - horizon)), std::sqrt(height / top_)) * t;
	}

	Vector3d AirLight::Again(double height, double up) const
	{
		return Exp(Between(again_, AgainWays, PlaceOf(up), std::sqrt(height / top_)));
	}

	void AirLight::MakeAgain()
	{
		constexpr int Up = 8, Around = 6, Steps = 12;
		again_.resize(AgainWays * AgainHeights);
		for (std::size_t n = 0; n < again_.size(); ++n)
		{
			const double t = static_cast<double>(n / AgainWays) / (AgainHeights - 1), height = top_ * t * t * 0.9999;
			const double starUp = UpAt(static_cast<double>(n % AgainWays) / (AgainWays - 1)), starAcross = std::sqrt(std::max(1.0 - starUp * starUp, 0.0));
			Vector3d sum, share;
			for (int i = 0; i < Up * Around; ++i)
			{
				const double up = 1.0 - 2.0 * (i / Around + 0.5) / Up, across = std::sqrt(1.0 - up * up), around = (i % Around + 0.5) * Pi / Around;
				const double c = across * std::cos(around) * starAcross + up * starUp;
				const Ray ray(radius_, top_, height, up, true);
				Vector3d through{1.0, 1.0, 1.0};
				double at = 0.0;
				for (int s = 0; s < Steps; ++s)
				{
					const double next = StepAt(s + 1, Steps, ray.end, ray.low), step = next - at, mid = 0.5 * (at + next);
					at = next;
					const double h = std::min(ray.HeightAt(mid), top_);
					const auto air = At(h);
					const double star = (ray.r * starUp + mid * c) / (radius_ + h);
					const auto left = Exp(-air.lost * step), toStar = ThroughKept(h, star), scattered = air.gas + air.haze;
					for (std::size_t k = 0; k < 3; ++k)
					{
						const double over = air.lost[k] > 0.0 ? (1.0 - left[k]) / air.lost[k] : 0.0;
						share[k] += through[k] * scattered[k] * over / (Up * Around);
						sum[k] += through[k] * scattered[k] * over * toStar[k] / (4.0 * Pi);
					}
					through = Times(through, left);
				}
				if (ray.lands)
				{
					const double star = (ray.r * starUp + ray.end * c) / radius_;
					sum += Times(through, ThroughKept(0.0, star)) * (std::max(star, 0.0) * GroundShare / Pi);
				}
			}
			for (std::size_t k = 0; k < 3; ++k)
				again_[n][k] = std::log(std::max(sum[k] / (Up * Around) / (1.0 - std::min(share[k], 0.98)), LeastAgain));
		}
	}

	Vector3d AirLight::Sky(double height, double up) const
	{
		constexpr int Up = 6, Around = 6;
		if (!(height < top_))
			return {};
		height = std::max(height, 0.0);
		const double across = std::sqrt(std::max(1.0 - up * up, 0.0));
		Vector3d sum;
		for (int i = 0; i < Up * Around; ++i)
		{
			// as many for as much light on something facing up
			const double wayUp = std::sqrt((i / Around + 0.5) / Up), wayAcross = std::sqrt(1.0 - wayUp * wayUp), around = (i % Around + 0.5) * Pi / Around;
			const double c = wayAcross * std::cos(around) * across + wayUp * up;
			sum += Look(height, wayUp, c, up).light;
		}
		return sum * (Pi / (Up * Around));
	}

	AirLight::Seen AirLight::Look(double height, double wayUp, double toStar, double up) const
	{
		constexpr int Steps = 16;
		const Ray ray(radius_, top_, height, wayUp, true);
		Seen seen;
		seen.lands = ray.lands;
		double at = 0.0;
		for (int s = 0; s < Steps; ++s)
		{
			const double next = StepAt(s + 1, Steps, ray.end, ray.low), step = next - at, mid = 0.5 * (at + next);
			at = next;
			const double h = std::min(ray.HeightAt(mid), top_);
			const auto air = At(h);
			const double star = (ray.r * up + mid * toStar) / (radius_ + h);
			const auto left = Exp(-air.lost * step), through = ThroughKept(h, star), again = Again(h, star);
			const auto give = Times(through, air.gas * GasPhase(toStar) + Times(air.haze, HazePhase(toStar, air.hazeForward, air.hazeBlue))) + Times(again, air.gas + air.haze);
			for (std::size_t k = 0; k < 3; ++k)
				seen.light[k] += air.lost[k] > 0.0 ? seen.through[k] * give[k] * (1.0 - left[k]) / air.lost[k] : 0.0;
			seen.through = Times(seen.through, left);
		}
		return seen;
	}
}
