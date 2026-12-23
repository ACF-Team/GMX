#pragma once

#include "editor/document.h"
#include "editor/map_file.h"
#include "editor/section.h"

#include <condition_variable>
#include <deque>
#include <expected>
#include <filesystem>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <variant>
#include <vector>

namespace gmx::editor
{
	/// A map that's open: its document, and a thread that saves it and keeps its autosave while it's edited
	class Session
	{
	public:
		/// Not saved anywhere yet. Its autosave is kept in a folder of its own in unsaved, or not at all for none
		explicit Session(const std::filesystem::path& unsaved = {});
		/// What was never saved comes back as edits, to undo or save. With the lock of one that has the map open already
		/// it's as it was last saved
		static std::expected<std::unique_ptr<Session>, std::string> Open(const std::filesystem::path& path, std::shared_ptr<FileLock> lock = nullptr);
		/// The newest one an editor that stopped left in unsaved. Null for none
		static std::unique_ptr<Session> Recover(const std::filesystem::path& unsaved);
		/// Waits for a save that's going
		~Session();

		Session(const Session&) = delete;
		Session& operator=(const Session&) = delete;

		Document& Map() { return document_; }
		Section& Settings() { return settings_; }
		/// How many edits came back from autosave, and what was mended in the files
		std::size_t Recovered() const { return recovered_; }
		const std::vector<std::string>& Warnings() const { return warnings_; }

		/// Where it was last saved or is being saved, empty for a map that wasn't yet
		std::filesystem::path Path() const;
		/// Whether it's different from its last save, or the one that's going
		bool Changed() const;
		bool Saving() const;
		/// Whether what's done now would be lost in a crash
		bool AutosaveFails() const;
		/// Whether the last save failed over what another program did to the files
		bool ChangedOutside() const;
		/// How many saves were made
		std::size_t Saves() const;
		std::shared_ptr<FileLock> Lock() const;

		using Done = std::function<void(const std::expected<MapFile::Saved, std::string>&)>;
		/// Saves the map as it is right now without waiting for it, and it's at path once that worked. done is called on the
		/// saving thread. over: whatever another program did to the files
		void Save(const std::filesystem::path& path, Done done, bool over = false);
		void Save(Done done) { Save(Path(), std::move(done)); }
		/// Called on the saving thread when saving or autosave begins to work or stops
		void Watch(std::function<void()> watcher);
		/// Removes the autosave: what isn't saved isn't wanted
		void Forget();
		/// Touches nothing on disk before that
		void After(std::shared_future<void> gone);
		/// Until all that's asked for so far is on disk
		void Wait();
		/// Waits, then lets go of the files. Nothing's kept from then on
		void Close();

	private:
		/// The map at some time
		struct Point
		{
			std::uint64_t state = 0;
			Section settings;
		};
		struct Job
		{
			Table objects;
			Point point;
			std::filesystem::path path;
			bool over = false;
			Done done;
		};
		struct Drop
		{
		};

		explicit Session(MapFile::Opened opened, bool temporary);
		void Start();
		void Work(std::stop_token stop);
		void Do(std::vector<Edit> edits, std::optional<Job> job, bool drop);
		bool IsAt(const std::optional<Point>& point) const { return point && document_.State() == point->state && settings_ == point->settings; }

		Document document_;
		Section settings_;
		std::size_t recovered_ = 0;
		std::vector<std::string> warnings_;

		mutable std::mutex mutex_;
		std::condition_variable_any wake_;
		std::condition_variable idle_;
		/// For the thread to do, oldest first
		std::deque<std::variant<Edit, Job, Drop>> work_;
		std::filesystem::path path_;
		/// None for what's on disk not being any of the map's states
		std::optional<Point> saved_ = Point{};
		/// The last one asked for, until it's done
		std::optional<Point> going_;
		std::filesystem::path goingPath_;
		std::size_t jobs_ = 0;
		std::size_t saves_ = 0;
		bool autosaveFails_ = false;
		bool outside_ = false;
		bool busy_ = false;
		std::shared_ptr<FileLock> lock_;
		std::shared_future<void> after_;
		std::function<void()> watcher_;
		/// The thread's own
		std::unique_ptr<MapFile> file_;
		std::jthread thread_;
	};
}
