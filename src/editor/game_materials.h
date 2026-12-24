#pragma once

#include "editor/game_files.h"

#include "gmx/world/vmt.h"
#include "gmx/world/vtf.h"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Materials as their VMTs have them, by the names maps use: "brick/brickwall001a"

namespace gmx::editor
{
	struct GameMaterial
	{
		/// With a patch's own over what it's of
		world::Vmt vmt;
		/// The VMTs it's from
		std::vector<std::string> files;

		/// "materials/brick/brickwall001a.vtf". Empty for one that isn't set
		std::string Texture(std::string_view parameter) const;
	};
	/// None when there's no such material
	std::optional<GameMaterial> ReadMaterial(const GameFiles& files, std::string_view name);

	/// Of the texture it's laid by, as CMaterial::GetMappingWidth. 0 0 when it isn't there
	std::pair<int, int> MaterialSize(const GameFiles& files, std::string_view name);

	/// A material's texture made small, for its picture. No bigger than about twice what was asked for
	struct SmallTexture
	{
		/// One mip. None for a material without a picture
		world::Texture texture;
		/// Its alpha is to see through
		bool clear = false;
		/// There's no such material, or no such texture
		bool missing = false;
		/// What it was made from, those that aren't there too
		std::vector<std::string> files;
	};
	/// Hammer's own for it, else the one it's painted with. The first frame
	SmallTexture SmallTextureOf(const GameFiles& files, std::string_view name, int size);
	/// Another number once one of them is another, or came or went
	std::uint64_t StampOf(const GameFiles& files, std::span<const std::string> names);

	struct Picture
	{
		int width = 0;
		int height = 0;
		/// Blue, green, red and alpha, a byte each, multiplied by the alpha. None for one without a picture
		std::vector<std::uint8_t> pixels;
		/// Some of it can be seen through
		bool clear = false;
		bool missing = false;
	};
	/// size on its long side, or smaller when it is
	Picture PictureOf(const SmallTexture& small, int size);
}
