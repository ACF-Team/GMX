#pragma once

#include "editor/game_files.h"
#include "editor/region.h"

#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace gmx::editor
{
	/// What a model's .mdl says of how it's used
	struct ModelInfo
	{
		/// Compiled with $staticprop
		bool isStatic = false;
		/// It has prop_data, for physics
		bool physical = false;
		/// Its prop_data lets it be static too
		bool allowStatic = false;
		/// Around its origin
		Box size;
	};
	/// None for what isn't one
	std::optional<ModelInfo> ModelInfoOf(std::span<const std::uint8_t> mdl);
	/// By a library's name, "props_c17/oildrum001.mdl"
	std::optional<ModelInfo> ReadModelInfo(const GameFiles& files, std::string_view model);

	/// The class the game keeps a prop with that model as: it removes one that's of another
	const char* PropClassOf(const ModelInfo& info);
}
