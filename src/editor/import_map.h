#pragma once

#include "editor/section.h"
#include "editor/table.h"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace gmx::editor
{
	/// A chunk of a .meshes file that objects have no place for, as the file has it
	struct Leftover
	{
		/// None for one that isn't part of an object
		Id object;
		std::string tag;
		std::vector<std::uint8_t> bytes;
	};

	struct ImportedMap
	{
		Table objects;
		/// The map's own: a section each for the world's keys, its place on earth, its view settings and whatever else is in
		/// its file
		Section settings;
		std::vector<Leftover> leftovers;
		/// What didn't come over as it was, a line each
		std::vector<std::string> warnings;
	};

	/// Called with the bytes read and all there are, by one thread at a time. False stops the import
	using ImportProgress = std::function<bool(std::uint64_t done, std::uint64_t total)>;

	/// Reads a VMF, its .meshes and its regions. Ids come from the ones in the files, the same each time.
	///
	/// Chunks inside an object's become settings named by their path: editor/color, modifiers/modifier#2/type. A visgroup
	/// is the object's folder, and any more it's in are folder settings. Sides of brushes are named by their mesh's id and
	/// face: 0123456789abcdef:4, or :0-31 for a displacement's
	std::expected<ImportedMap, std::string> ImportMap(const std::filesystem::path& path, const ImportProgress& progress = {});
	/// One without regions, from its files' contents
	std::expected<ImportedMap, std::string> ImportMap(std::string_view text, std::span<const std::uint8_t> meshes);
}
