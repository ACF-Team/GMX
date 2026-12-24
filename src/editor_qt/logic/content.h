#pragma once

#include "editor/game_files.h"
#include "editor/game_sounds.h"
#include "editor_qt/logic/editor.h"
#include "editor_qt/logic/store.h"

#include <condition_variable>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace gmx::editor
{
	/// What there is to make a map with: Garry's Mod's, its addons' and the editor's own. It's found in the background
	class Content
	{
	public:
		struct Places
		{
			/// Garry's Mod's folder
			std::filesystem::path game;
			/// What's in gmx.fgd
			std::string gmxFgd;
			/// Where what was found is kept for the next start, empty for nowhere
			std::filesystem::path kept;
		};

		/// arrived is called on any thread, whenever there's something to Take
		Content(Places places, std::function<void()> arrived);

		/// Looks for all of it
		void Find();
		/// What's packed in a compiled map comes first. Empty for none
		void UseMap(const std::filesystem::path& bsp);
		/// Puts what was found since the last time in the editor
		void Take(Editor& editor, const Store& store);
		/// After one was turned on or off
		void ReadFgds(const std::vector<Editor::Fgd>& fgds);
		/// Whether anything's still on its way
		bool Busy() const { return fgdWork_.Busy() || fileWork_.Busy(); }

		/// All that's in the game's folders and packs. Null until it's known
		const std::shared_ptr<const GameFiles>& Files() const { return files_; }
		/// As MaterialSize, each asked for once
		std::pair<int, int> SizeOf(const std::string& material);
		/// A sound's file among them, or the first one a sound script's plays
		std::string SoundFileOf(const std::string& sound) const;
		struct Sound
		{
			std::vector<std::uint8_t> bytes;
			/// "wav" or "mp3"
			std::string type;
		};
		/// done is called on another thread, not at all for one that can't be read
		void ReadSound(const std::string& sound, std::function<void(std::shared_ptr<const Sound>)> done);

	private:
		/// Does things one after the other on a thread of its own
		class Worker
		{
		public:
			Worker();
			void Do(std::function<void(std::stop_token)> job);
			bool Busy() const;

		private:
			mutable std::mutex mutex_;
			std::condition_variable_any wake_;
			std::vector<std::function<void(std::stop_token)>> jobs_;
			bool working_ = false;
			std::jthread thread_;
		};
		struct Found
		{
			std::shared_ptr<const GameFiles> files;
			std::shared_ptr<const std::vector<std::string>> materials;
			std::shared_ptr<const std::vector<std::string>> models;
			/// Files and sound scripts' names
			std::shared_ptr<const std::vector<std::string>> sounds;
			GameSounds scripts;
		};

		void FindFiles(const std::stop_token& stop);
		void AddMap(const std::filesystem::path& bsp, const std::stop_token& stop);
		void Arrive(std::shared_ptr<const GameFiles> files);
		std::vector<Editor::Fgd> FindFgds() const;
		void WriteLog(const std::vector<std::string>& lines) const;

		const Places places_;
		const std::function<void()> arrived_;

		// only for the thread that looks for files

		std::vector<GamePlace> known_;
		std::shared_ptr<const GameFiles> own_;
		std::filesystem::path map_;

		std::mutex mutex_;
		std::optional<std::vector<Editor::Fgd>> fgds_;
		std::optional<Fgd> classes_;
		std::optional<Found> found_;

		std::shared_ptr<const GameFiles> files_;
		std::map<std::string, std::pair<int, int>> sizes_;
		GameSounds scripts_;
		// last, so they end first

		Worker fgdWork_;
		Worker fileWork_;
		Worker soundWork_;
	};
}
