#pragma once

#include "editor/game_materials.h"

#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <list>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace gmx::editor
{
	/// Materials' small textures in a file, for the next start. Any thread
	class PictureFile
	{
	public:
		/// Made when it isn't there. Without one, and while another editor has it, nothing's kept
		explicit PictureFile(std::filesystem::path path);
		~PictureFile();

		/// None when it isn't in there, or was made from other files
		std::optional<SmallTexture> Find(const std::string& name, const GameFiles& files);
		void Put(const std::string& name, const SmallTexture& texture, const GameFiles& files);

		/// Started over past this
		static constexpr std::uint64_t Most = std::uint64_t(512) << 20;

	private:
		struct Opened;
		std::mutex mutex_;
		std::unique_ptr<Opened> open_;
	};

	/// Materials' pictures, made in the background as they're asked for, the last one asked for first
	class MaterialPictures
	{
	public:
		/// arrived is called on any thread, once until TakeArrived. Without a file nothing's kept
		MaterialPictures(std::filesystem::path file, int size, std::function<void()> arrived);
		~MaterialPictures();

		/// What they're made from
		void Use(std::shared_ptr<const GameFiles> files);
		/// Null while it's on its way
		std::shared_ptr<const Picture> Of(const std::string& material);
		void TakeArrived();
		/// Of all it has
		std::size_t Bytes() const;
		bool Busy() const;

		static constexpr std::size_t MostBytes = std::size_t(128) << 20;
		/// More than are seen at once. The first ones asked for are forgotten past it
		static constexpr std::size_t MostWaiting = 512;

	private:
		void Work(std::stop_token stop);

		struct Kept
		{
			std::shared_ptr<const Picture> picture;
			std::list<std::string>::iterator used;
		};

		const int size_;
		const std::function<void()> arrived_;
		PictureFile file_;

		mutable std::mutex mutex_;
		std::condition_variable_any wake_;
		std::shared_ptr<const GameFiles> files_;
		std::unordered_map<std::string, Kept> pictures_;
		/// The one asked for last first
		std::list<std::string> used_;
		std::size_t bytes_ = 0;
		std::vector<std::string> waiting_;
		std::vector<std::string> making_;
		bool told_ = false;
		/// Last, so they end first
		std::vector<std::jthread> threads_;
	};
}
