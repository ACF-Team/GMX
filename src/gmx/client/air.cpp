#include "gmx/client/air.h"

#include "gmx/client/draw_host.h"
#include "gmx/client/land_look.h"
#include "gmx/client/level_renderer.h"
#include "gmx/client/render_space.h"
#include "gmx/client/render_thread.h"
#include "gmx/client/sky_texture.h"
#include "gmx/world/air_light.h"
#include "gmx/world/atmosphere.h"
#include "shaderapi/gmx_shaderapi.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <future>
#include <memory>
#include <utility>
#include <vector>

namespace gmx::client
{
	namespace
	{
		using math::Vector3d;

		/// The light there is at night without a moon, from everywhere and on something facing up
		constexpr Vector3d NightGlow{0.02, 0.03, 0.055};
		constexpr Vector3d NightLight{0.03, 0.042, 0.07};
		/// How the eye gets used to the dark: what's lit by a share of a high sun's light looks lit by that to the power of
		/// 1 - Adapts
		constexpr double Adapts = 0.55;
		constexpr double LeastLight = 1e-7;
		constexpr double DuskSize = 0.07;
		/// air.glsl's SETTING
		constexpr double SettingSize = 0.022;
		/// The highest ground light is worked out for, as a share of the air's height
		constexpr double GroundReach = 0.02;
		/// How high the sun stands over a planet seen whole where it's lit as it is. The shaders have the rest of it
		constexpr double PlanetSun = 0.6;
		/// How far a map's land fades out at its edges, as a share of half its size, for an eye that's up high over it. From
		/// the first height to the second, as shares of that half too
		constexpr double LandFade = 0.25, LandFadeFrom = 0.08, LandFadeTo = 0.5;

		/// An atmosphere's tables. They're made again on another thread, the old ones serve until then
		struct Kept
		{
			int id = 0;
			std::uint64_t version = 0;
			std::array<world::AirAtHeight, world::AirLight::Heights> heights;
			std::shared_ptr<const world::AirLight> light;
			std::future<std::shared_ptr<const world::AirLight>> making;
			bool used = false;
		};

		/// The sky's light on something facing up, worked out not long ago
		struct SkyThen
		{
			std::weak_ptr<const world::AirLight> light;
			double height = 0.0, up = 0.0;
			Vector3d sky;
		};

		struct State
		{
			std::array<SkyThen, 8> skies;
			std::size_t nextSky = 0;
			std::vector<Kept> kept;
			/// Views being drawn now, one can have others in it
			std::vector<std::shared_ptr<const GmxAir>> views;
			/// Theirs
			std::vector<GmxClouds> clouds;
			std::vector<std::optional<world::LandBend>> bends;
			std::optional<AirLit> lit;
		};

		State& Current()
		{
			static State state;
			return state;
		}

		double Brightness(const Vector3d& light) { return light.x * 0.2126 + light.y * 0.7152 + light.z * 0.0722; }
		Vector3d Times(const Vector3d& a, const Vector3d& b) { return {a.x * b.x, a.y * b.y, a.z * b.z}; }

		Kept& Keep(State& state, const world::Atmosphere& air)
		{
			const auto version = world::AirLight::VersionOf(air);
			auto found = std::ranges::find_if(state.kept, [&](const Kept& kept) { return !kept.used && kept.version == version; });
			if (found == state.kept.end())
				found = std::ranges::find_if(state.kept, [&](const Kept& kept) { return !kept.used && kept.id == air.id; });
			if (found == state.kept.end())
				found = state.kept.emplace(state.kept.end());
			auto& kept = *found;
			kept.used = true;
			kept.id = air.id;
			if (kept.version != version)
			{
				kept.version = version;
				for (std::size_t i = 0; i < kept.heights.size(); ++i)
				{
					const double t = static_cast<double>(i) / static_cast<double>(kept.heights.size() - 1);
					kept.heights[i] = world::AirMakeupAt(air, air.top * t * t);
				}
			}
			if (kept.making.valid() && kept.making.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
				kept.light = kept.making.get();
			if (!kept.light)
				kept.light = std::make_shared<const world::AirLight>(air);
			else if (kept.light->Version() != version && !kept.making.valid())
				kept.making = std::async(std::launch::async, [air] { return std::make_shared<const world::AirLight>(air); });
			return kept;
		}

		/// Sky, again only when the height or the star has changed enough to see
		Vector3d SkyOn(const std::shared_ptr<const world::AirLight>& light, double top, double height, double up)
		{
			auto& state = Current();
			for (const auto& then : state.skies)
			{
				if (std::abs(then.up - up) < 5e-5 && std::abs(then.height - height) < 0.002 * (height + top * 2e-4) && then.light.lock() == light)
					return then.sky;
			}
			auto& then = state.skies[state.nextSky++ % state.skies.size()];
			then = {light, height, up, light->Sky(height, up)};
			return then.sky;
		}

		Vector3d ToOwn(const math::Matrix3x4d& place, const Vector3d& position)
		{
			const auto from = position - place.Origin();
			return {math::Dot(from, place.Column(0)), math::Dot(from, place.Column(1)), math::Dot(from, place.Column(2))};
		}

		Vector3d UpIn(const world::Atmosphere& air, const Vector3d& position)
		{
			if (air.shape != world::AirShape::Planet)
				return air.place.Column(2);
			const auto away = position - air.place.Origin();
			const double length = math::Length(away);
			return length > 0.0 ? away / length : air.place.Column(2);
		}

		void Put(GmxAtmosphere& out, const world::Atmosphere& air, const Kept& kept, const Vector3d& frame)
		{
			const auto origin = ToOwn(air.place, frame);
			for (int r = 0; r < 3; ++r)
			{
				const auto axis = air.place.Column(r);
				for (int k = 0; k < 3; ++k)
					out.place[r][k] = axis[static_cast<std::size_t>(k)];
				out.place[r][3] = origin[static_cast<std::size_t>(r)];
				out.extents[r] = std::abs(air.extents[static_cast<std::size_t>(r)]);
			}
			switch (air.shape)
			{
			case world::AirShape::Box:
				out.shape = GMX_AIR_BOX;
				break;
			case world::AirShape::Island:
				out.shape = GMX_AIR_ISLAND;
				break;
			case world::AirShape::Planet:
				out.shape = GMX_AIR_PLANET;
				break;
			default:
				out.shape = GMX_AIR_FLAT;
				break;
			}
			out.seaLevel = air.seaLevel;
			out.radius = world::LightRadiusOf(air);
			out.top = air.top;
			out.sideFade = air.sideFade;
			out.made = kept.version;
			auto put = [](float (&to)[3], const Vector3d& from) {
				for (std::size_t k = 0; k < 3; ++k)
					to[k] = static_cast<float>(from[k]);
			};
			for (std::size_t i = 0; i < kept.heights.size(); ++i)
			{
				const auto& from = kept.heights[i];
				auto& to = out.heights[i];
				put(to.gas, from.gas);
				put(to.haze, from.haze);
				put(to.lost, from.lost);
				to.hazeForward = static_cast<float>(from.hazeForward);
				to.hazeBlue = static_cast<float>(from.hazeBlue);
			}
		}

		void PutClouds(GmxClouds& out, const world::Atmosphere& air, int atmosphere)
		{
			for (const auto& from : air.clouds)
			{
				if (out.count >= GMX_CLOUDS)
					return;
				auto& to = out.clouds[out.count++];
				to.atmosphere = atmosphere;
				to.base = from.base;
				to.thickness = from.thickness;
				to.size = from.size;
				to.cover = static_cast<float>(from.cover);
				to.kind = static_cast<float>(from.kind);
				to.taken = static_cast<float>(from.taken);
				to.dark = static_cast<float>(from.dark);
				to.torn = static_cast<float>(from.torn);
				to.seed = from.seed;
				for (std::size_t k = 0; k < 3; ++k)
				{
					to.drift[k] = from.drift[k];
					to.color[k] = static_cast<float>(from.color[k]);
				}
			}
		}

		bool IsDrawn(const world::Atmosphere& air) { return air.visual && std::isfinite(air.top) && air.top > 0.0; }

		struct Seen
		{
			const world::Atmosphere* air = nullptr;
			std::shared_ptr<const world::AirLight> light;
			double cover = 0.0;
		};

		/// The light in the view, and how much brighter the eye takes it for
		AirLit LightIn(const world::Heavens& heavens, const Seen& seen, const Vector3d& eye, double bent, double& adapted)
		{
			AirLit lit;
			adapted = 1.0;
			Vector3d planetSky;
			double brightest = 0.0, there = 0.0, most = -1.0;
			const double height = seen.air ? std::max(world::HeightIn(*seen.air, eye), 0.0) : 0.0;
			const double low = seen.air ? std::min(height, seen.air->top * GroundReach) : 0.0;
			const auto up = seen.air ? UpIn(*seen.air, eye) : Vector3d{0.0, 0.0, 1.0};
			for (const auto& star : heavens.stars)
			{
				const auto way = math::Normalized(star.position ? *star.position - eye : star.direction);
				const double rise = math::Dot(up, way);
				Vector3d through{1.0, 1.0, 1.0}, near = through, sky, nearSky, planet;
				if (seen.light)
				{
					// the eye doesn't blink when the last of the sun goes
					through = seen.light->Through(height, rise, std::max(star.size, DuskSize));
					near = seen.light->Through(low, rise, std::max(star.size, SettingSize));
					sky = SkyOn(seen.light, seen.air->top, height, rise);
					nearSky = SkyOn(seen.light, seen.air->top, low, rise);
					if (bent > 0.0)
					{
						planet = seen.light->Through(low, PlanetSun, star.size) * bent;
						const auto daySky = SkyOn(seen.light, seen.air->top, low, PlanetSun) * bent;
						near = near * (1.0 - bent) + planet;
						nearSky = nearSky * (1.0 - bent) + daySky;
						planetSky += Times(star.light, daySky);
					}
				}
				brightest = std::max(brightest, Brightness(star.light));
				there += Brightness(Times(star.light, through)) * (0.5 + 0.5 * std::max(rise, 0.0)) + Brightness(Times(star.light, sky));
				lit.sky.sky += Times(star.light, nearSky);
				const auto direct = Times(star.light, near);
				if (Brightness(direct) > most)
				{
					most = Brightness(direct);
					lit.toStar = way;
					lit.starlight = direct;
					lit.planetSun = most > 0.0 ? Brightness(Times(star.light, planet)) / most : 0.0;
				}
			}
			if (brightest > 0.0 && seen.air)
			{
				// in space there's nothing around the eye to go by
				const double t = std::clamp((height / seen.air->top - 0.5) / 0.5, 0.0, 1.0), out = t * t * (3.0 - 2.0 * t);
				adapted = std::pow(there / brightest + LeastLight, -Adapts * (1.0 - out));
			}
			lit.starlight *= adapted;
			lit.sky.sky = lit.sky.sky * adapted + NightLight;
			lit.sky.ground = (lit.sky.sky + lit.starlight * std::lerp(std::max(lit.toStar.z, 0.0), PlanetSun, bent)) * world::GroundReflectivity;
			if (const double all = Brightness(lit.sky.sky); bent > 0.0 && all > 0.0)
				lit.planetSky = Brightness(planetSky * adapted) / all;
			const double t = std::clamp((lit.toStar.z + 0.15) / 0.55, 0.0, 1.0), day = std::lerp(1.0, t * t * (3.0 - 2.0 * t), lit.planetSky);
			lit.skyHere.sky = lit.sky.sky * day;
			lit.skyHere.ground = lit.sky.ground * day;
			return lit;
		}

		void Send(const std::shared_ptr<const GmxAir>& air)
		{
			if (auto* api = HostNow().ShaderApi())
				QueueOnRenderThread([api, air] { api->SetAir(air.get()); });
		}
	}

	bool HasAir()
	{
		auto* api = HostNow().ShaderApi();
		const auto& heavens = HostNow().Heavens();
		return api && api->SkyQuality() > 0 && (heavens.space || std::ranges::any_of(heavens.atmospheres, IsDrawn));
	}

	void BeginAir(const Vector3d& eye, const Vector3d& frame)
	{
		auto& state = Current();
		const auto& heavens = HostNow().Heavens();
		std::vector<Seen> seen;
		const auto at = eye + frame;
		for (auto& kept : state.kept)
			kept.used = false;
		if (!HasAir())
		{
			state.kept.clear();
			state.lit.reset();
			// a view with none in one that has
			if (!state.views.empty() && state.views.back())
				Send(nullptr);
			state.views.push_back(nullptr);
			state.clouds.push_back({});
			state.bends.push_back({});
			return;
		}
		for (const auto& air : heavens.atmospheres)
		{
			if (IsDrawn(air))
				seen.push_back({&air, nullptr, world::AirCoverAt(air, at)});
		}
		// those the eye's in, then the nearest
		std::ranges::stable_sort(seen, [&](const Seen& a, const Seen& b) {
			if (a.cover != b.cover)
				return a.cover > b.cover;
			return std::abs(world::HeightIn(*a.air, at)) < std::abs(world::HeightIn(*b.air, at));
		});
		if (seen.size() > GMX_AIRS)
			seen.resize(GMX_AIRS);
		auto out = std::make_shared<GmxAir>();
		// what's between its fields is compared too
		std::memset(static_cast<void*>(out.get()), 0, sizeof(GmxAir));
		GmxClouds clouds{};
		state.kept.reserve(state.kept.size() + seen.size());
		for (auto& each : seen)
		{
			const auto& kept = Keep(state, *each.air);
			each.light = kept.light;
			PutClouds(clouds, *each.air, out->atmosphereCount);
			Put(out->atmospheres[out->atmosphereCount++], *each.air, kept, frame);
		}
		std::optional<world::LandBend> bend;
		if (!seen.empty() && seen.front().air->shape == world::AirShape::Flat && seen.front().air->lightSpherical)
		{
			const auto& air = *seen.front().air;
			const double height = world::HeightIn(air, at), radius = world::LightRadiusOf(air), share = GmxLandBend(height / air.top);
			out->landBends = true;
			if (share > 0.0)
				bend = world::LandBend{share, radius, height, at, (at.y - air.place.Origin().y) / radius};
		}
		double adapted = 1.0;
		state.lit = LightIn(heavens, seen.empty() || (seen.front().cover <= 0.0 && !bend) ? Seen{} : seen.front(), at, bend ? bend->share : 0.0, adapted);
		out->planetSun = static_cast<float>(state.lit->planetSun);
		out->planetSky = static_cast<float>(state.lit->planetSky);
		for (const auto& star : heavens.stars)
		{
			if (out->starCount >= GMX_AIR_STARS)
				break;
			auto& to = out->stars[out->starCount++];
			const auto place = star.position ? *star.position - frame : math::Normalized(star.direction);
			for (std::size_t k = 0; k < 3; ++k)
			{
				to.place[k] = place[k];
				to.light[k] = static_cast<float>(star.light[k] * adapted);
			}
			to.distant = !star.position;
			to.size = static_cast<float>(star.size);
		}
		const auto level = HostNow().Level();
		out->waterFar = static_cast<float>(SeaMirrorsSky(eye, frame));
		const auto land = level ? LandLookOf(*level) : LandLook{};
		if (land.edges)
		{
			const auto half = (land.edges->max - land.edges->min) * 0.5;
			for (std::size_t i = 0; i < 2; ++i)
			{
				out->landMin[i] = land.edges->min[i] - frame[i];
				out->landMax[i] = land.edges->max[i] - frame[i];
			}
			const double least = std::min(half.x, half.y), over = at.z - land.edges->max.z;
			const double t = least > 0.0 ? std::clamp((over / least - LandFadeFrom) / (LandFadeTo - LandFadeFrom), 0.0, 1.0) : 0.0;
			out->landFade = static_cast<float>(LandFade * t * t * (3.0 - 2.0 * t) * (bend ? 1.0 - bend->share : 1.0));
		}
		const auto turn = heavens.space ? heavens.space->place : math::Matrix3x4d::Identity();
		for (int k = 0; k < 3; ++k)
		{
			const auto i = static_cast<std::size_t>(k);
			out->night[k] = static_cast<float>(NightGlow[i]);
			out->ground[k] = static_cast<float>(land.color[i]);
			out->space[k] = heavens.space ? static_cast<float>(heavens.space->color[i]) : 0.0f;
			const auto axis = turn.Column(k);
			for (int j = 0; j < 3; ++j)
				out->spaceTurn[k][j] = static_cast<float>(axis[static_cast<std::size_t>(j)]);
		}
		UseSkyTexture(heavens.space ? heavens.space->texture : std::string());
		out->starlight = heavens.space ? static_cast<float>(heavens.space->stars) : 0.0f;
		std::erase_if(state.kept, [](const Kept& kept) { return !kept.used && !kept.making.valid(); });
		Send(out);
		state.views.push_back(std::move(out));
		state.clouds.push_back(clouds);
		state.bends.push_back(bend);
	}

	void EndAir()
	{
		auto& views = Current().views;
		if (views.empty())
			return;
		const bool had = views.back() != nullptr;
		views.pop_back();
		Current().clouds.pop_back();
		Current().bends.pop_back();
		const auto outer = views.empty() ? nullptr : views.back();
		if (had || outer)
			Send(outer);
	}

	bool DrawAirSky()
	{
		const auto& views = Current().views;
		if (views.empty() || !views.back())
			return false;
		auto* api = HostNow().ShaderApi();
		const auto view = CurrentView(), projection = CurrentProjection();
		if (!api || !view || !projection)
			return false;
		return QueueOnRenderThread([api, view = *view, projection = *projection, scale = ToneMappingScale()] { api->DrawAirSky(view.data(), projection.data(), scale); });
	}

	bool DrawClouds()
	{
		const auto& all = Current().clouds;
		if (all.empty() || all.back().count == 0)
			return false;
		auto* api = HostNow().ShaderApi();
		const auto view = CurrentView(), projection = CurrentProjection();
		if (!api || !view || !projection)
			return false;
		return QueueOnRenderThread([api, clouds = all.back(), view = *view, projection = *projection, scale = ToneMappingScale()] {
			api->DrawClouds(clouds, view.data(), projection.data(), scale);
		});
	}

	std::optional<AirLit> CurrentAirLight()
	{
		return Current().lit;
	}

	std::optional<world::LandBend> CurrentLandBend()
	{
		const auto& bends = Current().bends;
		return bends.empty() ? std::nullopt : bends.back();
	}
}
