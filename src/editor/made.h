#pragma once

#include "editor/import_map.h"
#include "editor/section.h"
#include "editor/table.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <string>
#include <unordered_map>

// Maps that programs make things in, as gmximport does roads and buildings, and people change by hand. A program reads the
// map's settings, its ground and its folders as a VMF, and writes one with what it made. That goes in the map in place of
// what it made the last time, but for what was changed, moved or deleted since: that stays as people left it

namespace gmx::editor
{
	/// What programs made in a map the last time, by a hash of what's in each object. It's the file "made" in the map's folder
	class Made
	{
	public:
		static Made Read(const std::filesystem::path& map);
		std::expected<void, std::string> Write(const std::filesystem::path& map) const;

		std::unordered_map<Id, std::uint64_t> objects;
	};

	/// Everything there is, or only what has a tag as programs give, taken for made as it is now
	Made MadeNow(const Table& objects, const std::filesystem::path& map, bool everything);

	/// The map's settings, heightmaps and folders, and its atmospheres to know they're there, as a VMF and its .meshes
	std::expected<void, std::string> WriteForPrograms(const Table& objects, const Section& settings, const std::filesystem::path& vmf);

	struct Merged
	{
		Table objects;
		Section settings;
		Made made;
		/// New ones, ones made as they were the last time, and ones that aren't made any more
		std::size_t put = 0, same = 0, gone = 0;
		/// Left as people changed them, and left out as people deleted them
		std::size_t changed = 0, deleted = 0;
	};
	/// What a program made of WriteForPrograms' files, in the map
	Merged MergeMade(const Table& objects, const Section& settings, const Made& before, ImportedMap&& made, const std::filesystem::path& map);
}
