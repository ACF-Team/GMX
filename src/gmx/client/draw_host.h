#pragma once

#include "gmx/client/world_effects.h"
#include "gmx/level/level.h"
#include "gmx/math/vector.h"
#include "gmx/world/atmosphere.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

class IGmxShaderApi;
struct IDirect3DDevice9;

// The program a level is drawn in, and all the drawing takes from it: the game (client/game_drawing.h), or a program of
// GMX's own on the game's material system. Where the view is comes with each call to DrawLevel (client/level_renderer.h)

namespace gmx::client
{
	/// Asked on the main thread but where it says any
	class DrawHost
	{
	public:
		virtual ~DrawHost() = default;

		/// The level to draw, null for none
		virtual std::shared_ptr<const level::Level> Level() = 0;

		/// IMaterialSystem and IMaterialSystemHardwareConfig, null until they're loaded
		virtual void* Materials() = 0;
		virtual void* HardwareConfig() = 0;
		/// Null when the material system draws with another shader API. Any thread
		virtual IGmxShaderApi* ShaderApi() = 0;

		/// A file under the game's search paths. Nullopt when it isn't there or doesn't read whole
		virtual std::optional<std::vector<std::uint8_t>> ReadFile(const std::string& name) = 0;

		/// The material system's device, null until it's made, and how many times it was reset. Any thread
		virtual IDirect3DDevice9* Device();
		virtual int DeviceResets();
		/// Calls make, passing each IDirect3DTexture9 the device makes meanwhile on this thread to seen. Any thread
		virtual void WatchTexturesMade(const std::function<void()>& make, const std::function<void(void* texture)>& seen);
		virtual void LogDeviceMemory() {}

		/// Seconds, for the day cycle. Nullopt for a sun that stays
		virtual std::optional<double> Time() { return std::nullopt; }
		/// The letters of one of Source's light styles, 0 to 63 (client/light_switches.h)
		virtual std::string LightStyle(unsigned) { return "m"; }
		/// The way to the sun as env_sun has it. Nullopt without one
		virtual std::optional<math::Vector3d> EnvSun() { return std::nullopt; }
		/// The atmospheres, stars and space there are in this frame. It stays good until the next one
		virtual const world::Heavens& Heavens();
		/// gmx_sun_quality, gmx_detail_distance, gmx_mesh_detail, gmx_glow_amount, gmx_glow_light, gmx_lamp_amount and
		/// gmx_lamp_heads
		virtual int SunQuality();
		virtual float DetailDistance();
		virtual float MeshDetail();
		/// How much of what isn't in view to keep
		virtual float KeptShare();
		virtual float GlowAmount();
		virtual float GlowLight();
		virtual float LampAmount();
		virtual bool LampHeads();

		/// A level with light of its own is about to be drawn for the first time
		virtual void LitLevelDrawn() {}

		/// What's put on the level's surfaces: the decals shot since the last call, how many times they were cleared, and
		/// the shadows and flashlights by handle
		virtual std::vector<WorldDecal> TakeDecals() { return {}; }
		virtual std::uint64_t DecalClears() { return 0; }
		virtual const std::unordered_map<std::uint16_t, WorldShadow>& Shadows();
		/// Null when it isn't known
		virtual const ShadowInfo* ShadowInfoOf(std::uint16_t) { return nullptr; }
		/// Puts a flashlight on the render context. False when it can't
		virtual bool SetFlashlight(std::uint16_t) { return false; }
		virtual std::vector<WorldLight> Lights() { return {}; }

		/// The map's sky as a cubemap, an ITexture. Null without one
		virtual void* SkyCubemap() { return nullptr; }
	};

	/// Before anything's drawn or a level's loaded. It stays the caller's
	void SetDrawHost(DrawHost& host);
	DrawHost& HostNow();
	bool HasDrawHost();
}
