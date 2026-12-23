#pragma once

#include "editor/blocks.h"
#include "editor/document.h"
#include "editor/object_text.h"
#include "editor/section.h"
#include "editor/table.h"

#include <expected>
#include <filesystem>
#include <memory>
#include <string>
#include <unordered_set>
#include <vector>

// A map on disk: <map>.gmxmap, which has its settings, and a folder of the same name beside it. objects/ in there has
// every object as text, spread over files by the top bits of their ids, data/ the big arrays (blocks.h), and autosave
// what was done since it was last saved

namespace gmx::editor
{
	/// An edit found in autosave
	struct Recovered
	{
		std::string name;
		std::vector<Object> put;
		std::vector<Id> gone;
	};

	class MapFile
	{
	public:
		static constexpr std::string_view Extension = ".gmxmap";

		struct Opened;
		/// What went wrong when it can't be read
		static std::expected<Opened, std::string> Open(const std::filesystem::path& path);
		/// One that isn't there yet. Nothing's written before it's saved
		explicit MapFile(const std::filesystem::path& path);

		struct Saved
		{
			std::size_t files = 0;
			std::size_t bytes = 0;
		};
		/// Writes what's different from the last time. A crash in the middle of it leaves the map as it was, or as it was
		/// to be. objects can be a copy, saved while the map is edited
		std::expected<Saved, std::string> Save(const Table& objects, const Section& settings);

		/// Adds an edit to autosave. False when it can't be written
		bool Record(const Edit& edit);

		const std::filesystem::path& Path() const { return path_; }

	private:
		std::filesystem::path FileOf(std::size_t part, unsigned bits) const;
		void Finish();
		void Commit(const std::vector<std::filesystem::path>& written, const std::vector<std::filesystem::path>& gone);
		void Load(Opened& opened);
		void Recover(Opened& opened);

		std::filesystem::path path_;
		std::filesystem::path folder_;
		Blocks blocks_;
		ShapeTexts texts_;

		// as it is on disk
		Table saved_;
		Section settings_;
		bool exists_ = false;
		/// There are 2^bits_ files of objects
		unsigned bits_ = 0;
		/// Blocks by file
		std::vector<std::vector<std::string>> names_;
		/// Files that have to be written again whatever is in them
		std::vector<bool> stale_;
		/// Blocks autosave made
		std::unordered_set<std::string> loose_;
	};

	struct MapFile::Opened
	{
		std::unique_ptr<MapFile> file;
		Table objects;
		Section settings;
		/// What was done after it was last saved, oldest first
		std::vector<Recovered> unsaved;
		/// What was mended
		std::vector<std::string> warnings;
	};
}
