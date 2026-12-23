#pragma once

#include "editor/blocks.h"
#include "editor/document.h"
#include "editor/files.h"
#include "editor/object_text.h"
#include "editor/section.h"
#include "editor/table.h"

#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// A map on disk: <map>.gmxmap, which has its settings, and a folder of the same name beside it. objects/ in there has
// every object as text, spread over files by the top bits of their ids, data/ the big arrays (blocks.h), and autosave
// what was done since it was last saved. lock is there while an editor has the map open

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

		enum class For
		{
			/// Changes nothing on disk, and works while an editor saves it
			Reading,
			/// By one editor at a time
			Editing,
		};
		struct Opened;
		/// What went wrong when it can't be read. With the lock of an editor's that has it open, it's as it was last saved
		static std::expected<Opened, std::string> Open(const std::filesystem::path& path, For what = For::Reading, std::shared_ptr<FileLock> lock = nullptr);
		/// One that isn't there yet. Nothing's written before it's saved
		explicit MapFile(const std::filesystem::path& path);

		/// What only this computer keeps with a map, never in git: how it was looked at. Empty for none
		static std::string ReadViews(const std::filesystem::path& path);
		static void WriteViews(const std::filesystem::path& path, std::string_view text);

		/// For the autosave of a map that's saved nowhere. It goes when it's forgotten
		static std::unique_ptr<MapFile> Unsaved(const std::filesystem::path& path);
		/// What one of those was left with
		static std::expected<Opened, std::string> OpenUnsaved(const std::filesystem::path& path);

		struct Saved
		{
			std::size_t files = 0;
			std::size_t bytes = 0;
		};
		/// Writes what's different from the last time. A crash in the middle of it leaves the map as it was, or as it was
		/// to be. objects can be a copy, saved while the map is edited. What another program did to the files since stops it,
		/// unless it's over that
		std::expected<Saved, std::string> Save(const Table& objects, const Section& settings, bool over = false);
		/// Whether that's what stopped the last one
		bool ChangedOutside() const { return outside_; }
		/// Whether a save failed too late to leave the map as it was: it's as it was to be, for whoever opens it
		bool Unfinished() const { return unfinished_; }

		/// Adds an edit to autosave. False when it can't be written, and CatchUp can do it later
		bool Record(const Edit& edit);
		bool Behind() const { return behind_; }
		bool CatchUp();
		/// Removes the autosave
		void Forget();

		const std::filesystem::path& Path() const { return path_; }
		const std::shared_ptr<FileLock>& Lock() const { return lock_; }

	private:
		/// What tells that a file is still the one it was
		struct Stamp
		{
			std::uintmax_t size = 0;
			std::filesystem::file_time_type time;

			bool operator==(const Stamp&) const = default;
		};
		struct Seen
		{
			std::optional<Stamp> map;
			std::optional<Stamp> saving;
			/// By name
			std::unordered_map<std::string, Stamp> objects;

			bool operator==(const Seen&) const = default;
		};
		/// The list a save leaves when it's stopped
		struct Stopped
		{
			std::vector<std::filesystem::path> written;
			std::vector<std::filesystem::path> gone;
			std::optional<std::string> autosave;
		};

		static std::string NameOf(std::size_t part, unsigned bits);
		std::filesystem::path FileOf(std::size_t part, unsigned bits) const { return folder_ / "objects" / NameOf(part, bits); }
		std::string Explain(const std::exception& error, std::string_view what) const;

		Seen See() const;
		/// Finds what's missing or was changed since. False when that would be lost
		bool Check(const Seen& seen, bool over);
		void Hold(std::shared_ptr<FileLock> lock = nullptr);
		std::optional<Stopped> ReadStopped() const;
		void Finish();
		void Load(Opened& opened);
		void Recover(Opened& opened, bool keep);
		void DropLoose();
		void WriteGitFiles();
		std::string MapText(std::size_t parts, const Section& settings) const;
		std::string_view PartText(TextWriter& text, const Table& objects, std::size_t part, unsigned bits, std::vector<std::string>& names);

		std::optional<std::string> AutosaveOnDisk() const;
		void PrepareAutosave();
		std::uint64_t PutEdit(OutFile& file, const Edit& edit);
		Edit Difference() const;

		std::filesystem::path path_;
		/// The same two, of any length
		std::filesystem::path disk_;
		std::filesystem::path folder_;
		Blocks blocks_;
		ShapeTexts texts_;
		std::shared_ptr<FileLock> lock_;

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
		bool staleMap_ = false;
		/// Blocks to remove with the next save, if nothing has them then
		std::unordered_set<std::string> loose_;
		Seen seen_;
		bool outside_ = false;
		bool unfinished_ = false;

		/// The map with all that was recorded
		Table now_;
		std::string lastEdit_;
		/// The name in the first bytes of our autosave. None when there isn't one
		std::optional<std::string> autosave_;
		std::uint64_t autosaveSize_ = 0;
		/// Past it it's written again, with each object once
		std::uint64_t autosaveLimit_ = 0;
		bool behind_ = false;
		bool temporary_ = false;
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
