#pragma once

#include "editor/document.h"
#include "editor/map_file.h"
#include "editor/section.h"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <expected>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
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
		/// Not saved anywhere yet, and without an autosave until it is
		Session();
		/// What was never saved comes back as edits, to undo or save
		static std::expected<std::unique_ptr<Session>, std::string> Open(const std::filesystem::path& path);
		/// Waits for a save that's going
		~Session();

		Session(const Session&) = delete;
		Session& operator=(const Session&) = delete;

		Document& Map() { return document_; }
		Section& Settings() { return settings_; }
		/// How many edits came back from autosave, and what was mended in the files
		std::size_t Recovered() const { return recovered_; }
		const std::vector<std::string>& Warnings() const { return warnings_; }

		/// Empty for a map not saved yet
		const std::filesystem::path& Path() const { return path_; }
		/// Whether it's different from its last save, or the one that's going
		bool Changed() const { return failed_ || document_.State() != saved_ || settings_ != savedSettings_; }

		using Done = std::function<void(const std::expected<MapFile::Saved, std::string>&)>;
		/// Saves the map as it is right now, at path from then on, without waiting for it. done is called on the saving thread
		void Save(const std::filesystem::path& path, Done done);
		void Save(Done done) { Save(path_, std::move(done)); }
		/// Until all that's asked for so far is on disk
		void Wait();

	private:
		struct Job
		{
			Table objects;
			Section settings;
			std::filesystem::path path;
			Done done;
		};

		explicit Session(MapFile::Opened opened);
		void Start();
		void Work(std::stop_token stop);

		Document document_;
		Section settings_;
		Section savedSettings_;
		std::filesystem::path path_;
		std::uint64_t saved_ = 0;
		std::size_t recovered_ = 0;
		std::vector<std::string> warnings_;

		std::mutex mutex_;
		std::condition_variable_any wake_;
		std::condition_variable idle_;
		/// For the thread to do, oldest first
		std::deque<std::variant<Edit, Job>> work_;
		bool busy_ = false;
		std::atomic<bool> failed_ = false;
		/// The thread's own
		std::unique_ptr<MapFile> file_;
		std::jthread thread_;
	};
}
