#pragma once

#include "gmx/world/vmt.h"

#include <array>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <vector>

// How a wall's material glows, from keys of its .vmt:
//	"$selfillummask"      a texture. Its rgb is where the material glows and in what colour, on top of all light. Its alpha is
//	                      which window a texel is of, any number: a window is lit or dark as a whole, each time the texture
//	                      repeats and on each building's walls on its own. A window's texels have the same one, with the wall
//	                      around it, on borders of 4 texels where the texture is DXT5. Without an alpha it's all one window
//	"$selfillumtint"      "[r g b]" or "{r g b}", what the mask's colours are multiplied by, white by default
//	"$gmx_glow"           how bright, 1 (the default) for the mask's own colours. More is brighter
//	"$gmx_glowfar"        how much of that is left once a building's too far off for windows and only a box: 1 (the default) for
//	                      as much light as its windows gave, 0 for none
//	"$gmx_glowlight"      how far its light reaches, in units. 0 (the default) for one that gives off none. With any the wall round
//	                      its lit windows gets some too
//	"$gmx_glowamount"     how many of its windows are lit, 0 to 1 (the default). Read as it's drawn: a material proxy or
//	                      Lua can change it
// The mask's mips have to be made in linear light, or it's darker from afar than from near.
// It's LightmappedGeneric's, on what GMX draws: buildings, meshes, roads, signs and foliage, whose glows go with
// the lights on it. The engine draws a stock map's walls, and the game's shader has no texture there for it. Models have Valve's own
// $selfillummask

namespace gmx::world
{
	struct Glow
	{
		/// As the material system names it, "folder/texture"
		std::string mask;
		std::array<float, 3> tint{1.0f, 1.0f, 1.0f};
		float brightness = 1.0f;
		float farShare = 1.0f;
		float light = 0.0f;
	};

	/// Nullopt for a material that doesn't glow
	std::optional<Glow> ReadGlow(const Vmt& vmt);

	struct GlowMask
	{
		/// Linear, over all of it, as its small mips have it
		std::array<float, 3> mean{};
		/// How many windows there are across it and down
		std::array<float, 2> windows{1.0f, 1.0f};
		/// Cut into this many equal squares across and down, each within one window: their alphas, row by row. 0 where it takes more
		/// than GlowSquares of them
		std::array<int, 2> squares{};
		std::vector<std::uint8_t> alphas;
		/// Its windows as a grid, row by row: each one's mean colour, linear, with the wall round it, and its alpha. Empty where
		/// there are more than GlowWindows
		struct Window
		{
			std::array<float, 3> colour{};
			std::uint8_t alpha = 0;
		};
		std::array<int, 2> grid{};
		std::vector<Window> cells;
	};
	inline constexpr int GlowSquares = 1024;
	inline constexpr int GlowWindows = 256;

	std::expected<GlowMask, std::string> MeasureGlowMask(std::span<const std::uint8_t> vtf);

	/// 0 to 1, a window's own: it's lit while that's under how many of them are. x and y are which of the texture's repeats
	/// it's in, window is its alpha and wall its wall's number, both 0 to 255. The shader's GmxGlowNumber
	float GlowNumber(int x, int y, std::uint32_t window, std::uint32_t wall);

	/// Far off a building is a box of gmx/lod_flat, which is white all over. What its walls glow like is in the texel in place of
	/// one, as the building recipe puts it there
	struct FarGlow
	{
		/// Two materials, and how much of the wall is as either. -1 for none
		std::array<int, 2> materials{-1, -1};
		std::array<float, 2> shares{};
		/// How many times as bright it is from above, in eighths of a doubling
		int above = 0;
	};

	FarGlow ReadFarGlow(const float (&texel)[2], std::uint32_t colour);

	/// How many materials a level's boxes can glow like, none among them. gmx_shaderapi.h's
	inline constexpr int FarGlows = 64;

	/// One of them and how much, for a vertex's texel on the GPU
	float FarGlowTexel(int glow, float share);
	/// The share back, as the shader has it
	float FarGlowShare(float texel);
}
