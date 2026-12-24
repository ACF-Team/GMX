#pragma once

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>

namespace gmx::editor
{
	/// "town.gmxmap is missing", with the whole path beside it
	struct FileProblem : std::runtime_error
	{
		FileProblem(std::filesystem::path path, std::string_view problem);

		std::filesystem::path path;
		std::string problem;
	};

	// all of these throw FileProblem

	std::string ReadFile(const std::filesystem::path& path);
	/// On the disk when it returns
	void WriteFile(const std::filesystem::path& path, std::span<const std::byte> bytes);
	inline void WriteFile(const std::filesystem::path& path, std::string_view text) { WriteFile(path, std::as_bytes(std::span(text))); }
	/// In place of any file there. Tries again for a moment when something has it open
	void MoveFileOver(const std::filesystem::path& from, const std::filesystem::path& to);
	/// Nothing for one that isn't there. Tries again as MoveFileOver does
	void RemoveFile(const std::filesystem::path& path);
	void MakeFolder(const std::filesystem::path& path);
	/// Doesn't throw or wait. False when it's still there
	bool DropFile(const std::filesystem::path& path);

	/// A file being written
	class OutFile
	{
	public:
		/// With what it has up to at kept, or a new one for 0
		explicit OutFile(const std::filesystem::path& path, std::uint64_t at = 0);
		void Write(std::span<const std::byte> bytes);
		/// On the disk when it returns. Not finished it may not be whole
		void Finish();

	private:
		struct Close
		{
			void operator()(std::FILE* file) const { std::fclose(file); }
		};

		std::filesystem::path path_;
		std::unique_ptr<std::FILE, Close> file_;
	};

	/// Held for as long as this is, by one program at a time. The system lets go of it when the program crashes
	class FileLock
	{
	public:
		/// Null where nothing can be written. Throws FileProblem when another has it
		static std::shared_ptr<FileLock> Take(const std::filesystem::path& path);
		~FileLock();

		FileLock(const FileLock&) = delete;
		FileLock& operator=(const FileLock&) = delete;

	private:
		FileLock(std::filesystem::path path, std::intptr_t file) : path_(std::move(path)), file_(file) {}

		std::filesystem::path path_;
		std::intptr_t file_;
	};

	/// The same place, for files in it to have any length of path
	std::filesystem::path LongPath(const std::filesystem::path& path);
	/// However the two are written
	bool SamePath(const std::filesystem::path& a, const std::filesystem::path& b);
	/// For messages
	std::string TextOf(const std::filesystem::path& path);
	/// UTF-8 with forward slashes, and back
	std::string SlashedOf(const std::filesystem::path& path);
	std::filesystem::path PathOf(std::string_view text);

	/// Called with each file about to be made, changed, moved over or removed. For tests: what it throws happens to the file
	inline std::function<void(const std::filesystem::path&)> beforeFileChange;
}
