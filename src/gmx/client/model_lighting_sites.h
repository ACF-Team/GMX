#pragma once

#include "gmx/patching/site.h"

#include <cstddef>

// engine.dll's sites for model lighting on a GMX map (model_lighting_patch.h), as in 2026.09.17

namespace gmx::client::sites
{
	inline constexpr Site ComputeStaticLighting = Site("ComputeStaticLightingForCacheEntry")
		.WithSignature(Windows64,
			"48 89 5C 24 10 48 89 6C 24 18 56 57 41 56 48 83 EC 30 65 48 8B 04 25 58 00 00 00 48 8B E9 44 8B 15 ?? ?? ?? ?? 41 0F B6");

	inline constexpr Site AddWorldLight = Site("AddWorldLightToLightingState")
		.WithSignature(Windows64,
			"48 89 5C 24 20 48 89 54 24 10 55 56 41 54 41 55 41 57 48 8D 6C 24 F1 48 81 EC A0 00 00 00 44 8B 69 28 4D 8B F9 49 8B F0");

	/// R_StudioInitLightingCache (0x1801e33c0 in 2026.09.17): clears the 0x4de968 bytes of entries
	inline constexpr Site InitLightingCache = Site("R_StudioInitLightingCache")
		.WithSignature(Windows64, "48 8D 35 ?? ?? ?? ?? 33 D2 48 8B CE 41 B8 68 E9 4D 00", 0xf);

	/// (this, model, matrix, lighting state, colours, constant direction, how much): a resting prop's light in its vertices
	/// (engine.dll 0x180108f10 in 2026.12.03)
	inline constexpr Site ComputeVertexLighting = Site("CModelRender::ComputeModelVertexLighting")
		.WithSignature(Windows64,
			"48 8B C4 4C 89 40 18 48 89 50 10 55 53 56 41 54 41 55 41 56 41 57 48 8D A8 28 FE FF FF 48 81 EC");

	// CBaseLightCache: LightingStateInfo_t, then the static LightingState_t (r_boxcolor[6], numlights, locallight[4])
	inline constexpr Value<std::ptrdiff_t> CacheHasSkylight = Value<std::ptrdiff_t>("CBaseLightCache: whether it has skylight")
		.With(Windows64, 0x10);
	inline constexpr Value<std::ptrdiff_t> CacheStaticState = Value<std::ptrdiff_t>("CBaseLightCache: its static LightingState_t")
		.With(Windows64, 0x18);
	inline constexpr Value<std::ptrdiff_t> StateLightCount = Value<std::ptrdiff_t>("LightingState_t: numlights")
		.With(Windows64, 0x48);
	inline constexpr Value<std::ptrdiff_t> StateLocalLights = Value<std::ptrdiff_t>("LightingState_t: locallight")
		.With(Windows64, 0x50);
	inline constexpr Value<std::size_t> LightingStateSize = Value<std::size_t>("LightingState_t: size")
		.With(Windows64, 0x70);
	inline constexpr Value<std::ptrdiff_t> CacheLightingFlags = Value<std::ptrdiff_t>("CBaseLightCache: its lighting flags")
		.With(Windows64, 0x1e8);
	inline constexpr Value<std::ptrdiff_t> CacheLightStyles = Value<std::ptrdiff_t>("CBaseLightCache: its light styles")
		.With(Windows64, 0x1f0);
	inline constexpr Value<std::size_t> LightStyleBytes = Value<std::size_t>("CBaseLightCache: its light styles' size")
		.With(Windows64, 16);
}
