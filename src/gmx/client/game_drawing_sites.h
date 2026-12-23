#pragma once

#include "gmx/patching/site.h"

#include <cstddef>
#include <string_view>

// engine.dll's mat_fullbright site (game_drawing.h)

namespace gmx::client::sites
{
	/// What the engine prints before it sets mat_fullbright 1 for a map without lighting data
	inline constexpr Value<std::string_view> LevelUnlitMessage =
		Value<std::string_view>("\"Level unlit\" message").With(Windows64, "Level unlit, setting 'mat_fullbright 1'\n");
	/// How far past the lea of that message the lea of mat_fullbright is looked for
	inline constexpr Value<std::ptrdiff_t> FullbrightReach = Value<std::ptrdiff_t>("mat_fullbright lea reach").With(Windows64, 0x40);
	/// lea rcx, mat_fullbright, then call ConVar::SetValue(int) (engine.dll 0x1800f05b2 in 2026.12.03): checked at each place
	/// after the message's lea, the first that fits is it
	inline constexpr Site FullbrightConVar = Site("lea rcx, mat_fullbright").WithSignature(Windows64, "48 8D 0D {convar:rel32}");
}
