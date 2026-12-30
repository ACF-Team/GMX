#pragma once

#include "gmx/client/near_lamps.h"
#include "gmx/client/sun_cascades.h"

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>

struct IDirect3DTexture9;

// The shadows of the lamps near the view. The map of their light from above (client/light_above.h) lights everything, and
// the shaders take a lamp's part of it away where its shadow map has something in between (gmx_lamps.slang). A map looks straight down
// from the lamp's light, so on level ground its texels are all as big.
// What stands still, GMX's world, is drawn into a map once. What moves is looked for every few frames, and drawn again while it does,
// the lamps that light most first, as often as there's time for. gmx_lamp_shadows is how many lamps have them

namespace gmx::client
{
	/// Draws what a lamp shines on into its map's depth: the world with moves off, all else with it. What it gives back is the same
	/// for as long as nothing of that moves, and 0 where there's nothing
	using LampPass = std::function<std::uint64_t(const SunCascade& from, bool moves, void* target, void* depth)>;

	class LampShadows
	{
	public:
		explicit LampShadows(std::shared_ptr<const LightAbove::Lamps> lamps);
		~LampShadows();
		LampShadows(const LampShadows&) = delete;
		LampShadows& operator=(const LampShadows&) = delete;

		/// Before the main view. world: another number once what stands still changed. amounts: LightAbove's. Main thread
		void Draw(const SunView& view, std::uint64_t world, std::span<const GmxLampAmount> amounts, const LampPass& pass);

	private:
		bool MakeTarget(int side);
		void Give(std::span<const GmxLampAmount> amounts);

		NearLamps near_;
		void* noColour_ = nullptr;
		void* depth_ = nullptr;
		IDirect3DTexture9* device_ = nullptr;
		bool failed_ = false;
		bool given_ = false;
		std::uint64_t frame_ = 0;
		/// Milliseconds of the main thread's there are left to draw with, under 0 for too many used
		double left_ = 0.0;
		int resets_ = -1;
		std::chrono::steady_clock::time_point last_{};
	};
}
