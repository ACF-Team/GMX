#pragma once

#include "gmx/math/vector.h"

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>

// A GMX map never changes once it's loaded: the same ray against its world ends the same way. The client asks for the
// same ones over and over: the engine lights a model twice from the same place, and Lua traces from what stands still

namespace gmx::engine
{
	/// All that a trace against the map's world depends on, besides the map. No padding: it's compared by its bytes
	struct WorldRay
	{
		math::Vector3d start;
		math::Vector3d delta;
		/// What the trace is written relative to
		math::Vector3d frame;
		/// Ray_t's m_StartOffset and m_Extents
		std::array<float, 3> startOffset{};
		std::array<float, 3> extents{};
		std::uint32_t mask = 0;
		std::uint8_t isRay = 0;
		/// A miss ends in the sky (SkyOnMiss)
		std::uint8_t sky = 0;
		std::uint16_t unused = 0;
	};
	static_assert(sizeof(WorldRay) == 9 * sizeof(double) + 6 * sizeof(float) + 8);

	/// Traces by their rays, the last one of those that share a place. For one thread
	template <std::size_t TraceBytes, std::size_t PlaceCount = 1024>
	class TraceMemo
	{
	public:
		using Trace = std::array<std::byte, TraceBytes>;
		static constexpr std::size_t Places = PlaceCount;

		/// Null when it isn't known. map: the map it's in, of whatever type
		const Trace* Find(const std::shared_ptr<const void>& map, const WorldRay& ray) const
		{
			if (places_.empty() || !Same(map))
				return nullptr;
			const auto& place = places_[PlaceOf(ray)];
			return place.used && std::memcmp(&place.ray, &ray, sizeof(ray)) == 0 ? &place.trace : nullptr;
		}

		void Keep(const std::shared_ptr<const void>& map, const WorldRay& ray, const std::byte* trace)
		{
			if (places_.empty() || !Same(map))
			{
				places_.assign(Places, {});
				map_ = map;
			}
			auto& place = places_[PlaceOf(ray)];
			place.used = true;
			place.ray = ray;
			std::memcpy(place.trace.data(), trace, TraceBytes);
		}

	private:
		struct Place
		{
			WorldRay ray;
			Trace trace;
			bool used = false;
		};

		/// By owner: another map can get a gone one's address
		bool Same(const std::shared_ptr<const void>& map) const { return !map_.owner_before(map) && !map.owner_before(map_); }

		static std::size_t PlaceOf(const WorldRay& ray)
		{
			const auto words = std::bit_cast<std::array<std::uint64_t, sizeof(WorldRay) / sizeof(std::uint64_t)>>(ray);
			std::uint64_t hash = 0;
			for (auto word : words)
				hash = std::rotl((hash ^ word) * 0x9E3779B97F4A7C15ull, 29);
			return static_cast<std::size_t>(hash ^ (hash >> 32)) % Places;
		}

		std::weak_ptr<const void> map_;
		std::vector<Place> places_;
	};
}
