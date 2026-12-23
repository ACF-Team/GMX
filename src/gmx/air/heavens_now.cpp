#include "gmx/air/heavens_now.h"

#include "gmx/level/level.h"
#include "gmx/server/entities.h"

#if defined(_WIN32)
#include "gmx/client/sun_shadows_patch.h"
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <memory>
#include <vector>

namespace gmx::air
{
	namespace
	{
		struct Part
		{
			world::HeavenPart now;
			/// Its place when its motion was last taken, and the motion then
			math::Matrix3x4d sampled;
			double sampledAt = 0.0;
			Motion last;
		};

		/// What of a map stays the same
		struct MapKeys
		{
			std::weak_ptr<const level::Level> level;
			bool read = false;
			std::optional<world::Star> sun;
			bool followsEnvSun = true;
			double outside = 1.0;
		};

		struct State
		{
			std::vector<Part> parts;
			std::optional<double> outside;
			double now = 0.0;
			bool stale = true;
			world::Heavens heavens;
			/// Where the sun was that went into it
			std::optional<math::Vector3d> sun;
			MapKeys map;
		};

		State& Of(Realm realm)
		{
			static std::array<State, 2> states;
			return states[static_cast<std::size_t>(realm)];
		}

		double tickInterval = 1.0 / 66.0;

		const MapKeys& KeysOfMap(State& state)
		{
			auto level = level::CurrentLevel();
			auto& map = state.map;
			if (map.read && map.level.lock() == level)
				return map;
			map = {.level = level, .read = true};
			state.stale = true;
			if (!level)
				return map;
			auto entities = world::ParseKeyValueBlocks(level->entities);
			map.sun = world::SunOfMap(entities);
			map.outside = world::OutsideAirOfMap(entities);
			for (const auto& entity : entities)
			{
				if (entity.Get("classname") == "light_environment")
				{
					map.followsEnvSun = entity.Number("sunfollowsenvsun").value_or(1.0) != 0.0;
					break;
				}
			}
			// as the map tools worked it out
			constexpr int SkyLight = 3;
			for (const auto& light : level->light.worldLights)
			{
				if (light.type != SkyLight || !map.sun)
					continue;
				map.sun->direction = -math::Normalized(math::Vector3d{light.normal[0], light.normal[1], light.normal[2]});
				map.sun->light = {light.intensity[0], light.intensity[1], light.intensity[2]};
				break;
			}
			return map;
		}

		/// light_environment's, the way env_sun points
		std::optional<world::Star> SunNow(Realm realm, const MapKeys& map)
		{
			auto sun = map.sun;
#if defined(_WIN32)
			auto toward = realm == Realm::Client && map.followsEnvSun ? client::EnvSunDirection() : std::nullopt;
			if (toward && math::Length(*toward) > 0.5)
			{
				if (!sun)
				{
					sun.emplace();
					sun->light = math::Vector3d{1.0, 1.0, 1.0} * (200.0 / 255.0);
				}
				sun->direction = math::Normalized(*toward);
			}
#else
			(void)realm;
#endif
			return sun;
		}

		/// Where the server's entity is right now. False when it's gone
		bool Place(world::HeavenPart& part)
		{
			auto* entities = server::TrackedEntities();
			if (!entities)
				return true;
			auto* entity = entities->FromHandle(static_cast<std::uint32_t>(part.id));
			if (!entity)
				return false;
			const auto& binary = entities->Binary();
			if (entities->AbsTransformDirty(entity))
				reinterpret_cast<void (*)(std::byte*)>(binary.calcAbsolutePosition)(entity);
			part.place = entities->ToWorld(entity);
			std::uint32_t parent;
			std::memcpy(&parent, entity + binary.moveParentOffset, sizeof(parent));
			part.parent = entities->FromHandle(parent) ? static_cast<int>(parent) : 0;
			return true;
		}

		/// Moved, removed or parented since. The server's only: the client's say so each frame
		void Refresh(State& state)
		{
			std::erase_if(state.parts, [&](Part& part) {
				auto before = part.now.place;
				int parent = part.now.parent;
				if (!Place(part.now))
					return state.stale = true;
				state.stale |= part.now.place != before || part.now.parent != parent;
				return false;
			});
		}

		void Sample(Part& part, double seconds)
		{
			auto motion = MotionBetween(part.sampled, part.now.place, seconds);
			auto counts = Slower(motion, part.last);
			part.now.velocity = counts.velocity;
			part.now.spin = counts.spin;
			part.last = motion;
			part.sampled = part.now.place;
		}
	}

	Motion MotionBetween(const math::Matrix3x4d& from, const math::Matrix3x4d& to, double seconds)
	{
		if (!(seconds > 0.0))
			return {};
		Motion motion;
		motion.velocity = (to.Origin() - from.Origin()) / seconds;
		// to * from's inverse: the turn, its axis in the world
		double turn[3][3];
		for (int row = 0; row < 3; ++row)
		{
			for (int column = 0; column < 3; ++column)
				turn[row][column] = to.m[row][0] * from.m[column][0] + to.m[row][1] * from.m[column][1] + to.m[row][2] * from.m[column][2];
		}
		math::Vector3d axis{turn[2][1] - turn[1][2], turn[0][2] - turn[2][0], turn[1][0] - turn[0][1]};
		double twiceSine = math::Length(axis), twiceCosine = turn[0][0] + turn[1][1] + turn[2][2] - 1.0;
		if (twiceSine > 1e-9)
			motion.spin = axis * (std::atan2(twiceSine, twiceCosine) / twiceSine / seconds);
		return motion;
	}

	Motion Slower(const Motion& a, const Motion& b)
	{
		return {
			math::LengthSqr(a.velocity) <= math::LengthSqr(b.velocity) ? a.velocity : b.velocity,
			math::LengthSqr(a.spin) <= math::LengthSqr(b.spin) ? a.spin : b.spin,
		};
	}

	const world::Heavens& HeavensNow(Realm realm)
	{
		auto& state = Of(realm);
		const auto& map = KeysOfMap(state);
		if (realm == Realm::Server)
			Refresh(state);
		auto sun = SunNow(realm, map);
		auto toward = sun ? std::optional(sun->direction) : std::nullopt;
		if (!state.stale && toward == state.sun)
			return state.heavens;
		std::vector<world::HeavenPart> parts;
		parts.reserve(state.parts.size());
		for (const auto& part : state.parts)
			parts.push_back(part.now);
		state.heavens = world::MakeHeavens(parts, sun, state.now, state.outside.value_or(map.outside));
		state.sun = toward;
		state.stale = false;
		return state.heavens;
	}

	bool ChangesDrag(Realm realm)
	{
		auto& state = Of(realm);
		if (OutsideAir(realm) != 1.0)
			return true;
		return std::ranges::any_of(state.parts, [](const Part& part) {
			return part.now.kind == world::HeavenKind::Atmosphere && part.now.values[world::atmosphere_key::Physical].x != 0.0;
		});
	}

	void SetPart(Realm realm, const world::HeavenPart& given, double now)
	{
		auto& state = Of(realm);
		state.now = now;
		state.stale = true;
		auto known = std::ranges::find(state.parts, given.id, [](const Part& part) { return part.now.id; });
		if (known == state.parts.end())
		{
			state.parts.push_back({.now = given, .sampled = given.place, .sampledAt = now});
			return;
		}
		auto velocity = known->now.velocity, spin = known->now.spin;
		known->now = given;
		known->now.velocity = velocity;
		known->now.spin = spin;
		if (realm == Realm::Client && now > known->sampledAt)
		{
			Sample(*known, now - known->sampledAt);
			known->sampledAt = now;
		}
	}

	void RemovePart(Realm realm, int id)
	{
		auto& state = Of(realm);
		state.stale |= std::erase_if(state.parts, [&](const Part& part) { return part.now.id == id; }) != 0;
	}

	void SetTime(Realm realm, double now)
	{
		auto& state = Of(realm);
		state.stale |= state.now != now;
		state.now = now;
	}

	void SetOutsideAir(Realm realm, std::optional<double> outside)
	{
		auto& state = Of(realm);
		state.stale |= state.outside != outside;
		state.outside = outside;
	}

	double OutsideAir(Realm realm)
	{
		auto& state = Of(realm);
		return state.outside.value_or(KeysOfMap(state).outside);
	}

	void SetTickInterval(double seconds)
	{
		if (seconds > 0.0)
			tickInterval = seconds;
	}

	void BeginServerFrame()
	{
		auto& state = Of(Realm::Server);
		if (state.parts.empty())
			return;
		Refresh(state);
		for (auto& part : state.parts)
		{
			auto velocity = part.now.velocity, spin = part.now.spin;
			Sample(part, tickInterval);
			state.stale |= part.now.velocity != velocity || part.now.spin != spin;
		}
	}

	void ForgetHeavens(Realm realm)
	{
		Of(realm) = {};
	}
}
