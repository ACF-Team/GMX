#include "editor/files.h"

#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <format>
#include <system_error>
#include <thread>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace gmx::editor
{
	namespace
	{
		std::FILE* Open(const std::filesystem::path& path, const char* how)
		{
#ifdef _WIN32
			if (how[0] == 'r' && how[1] == 'b')
			{
				// what reads a map never keeps an editor from saving it
				auto handle = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
				if (handle == INVALID_HANDLE_VALUE)
					return nullptr;
				const int number = _open_osfhandle(reinterpret_cast<std::intptr_t>(handle), _O_RDONLY | _O_BINARY);
				if (number == -1)
				{
					CloseHandle(handle);
					return nullptr;
				}
				return _fdopen(number, "rb");
			}
			std::FILE* file = nullptr;
			const std::wstring wide(how, how + std::char_traits<char>::length(how));
			_wfopen_s(&file, path.c_str(), wide.c_str());
			return file;
#else
			return std::fopen(path.c_str(), how);
#endif
		}

		void Changing(const std::filesystem::path& path)
		{
			if (beforeFileChange)
				beforeFileChange(path);
		}

		std::string_view Unwritten(bool full)
		{
			return full ? "can't be written, the disk is full" : "can't be written";
		}

		/// Virus scanners and the like have new files open for a moment
		template <class Fn>
		std::error_code TryFor(std::chrono::milliseconds time, Fn&& fn)
		{
			const auto end = std::chrono::steady_clock::now() + time;
			for (;;)
			{
				std::error_code error;
				fn(error);
				if (!error || error == std::errc::no_such_file_or_directory || error == std::errc::no_space_on_device || std::chrono::steady_clock::now() >= end)
					return error;
				std::this_thread::sleep_for(std::chrono::milliseconds(20));
			}
		}
		constexpr std::chrono::milliseconds Patience(600);
	}

	FileProblem::FileProblem(std::filesystem::path at, std::string_view what)
		: std::runtime_error(std::format("{} {}", TextOf(at.filename()), what)), path(std::move(at)), problem(what)
	{
	}

	std::string TextOf(const std::filesystem::path& path)
	{
		auto text = path.u8string();
		return {text.begin(), text.end()};
	}

	std::string SlashedOf(const std::filesystem::path& path)
	{
		auto text = path.generic_u8string();
		return {text.begin(), text.end()};
	}

	std::filesystem::path PathOf(std::string_view text)
	{
		return std::u8string(text.begin(), text.end());
	}

	std::string ReadFile(const std::filesystem::path& path)
	{
		std::unique_ptr<std::FILE, decltype([](std::FILE* file) { std::fclose(file); })> file(Open(path, "rb"));
		std::error_code error;
		if (!file)
			throw FileProblem(path, std::filesystem::exists(path, error) || error ? "can't be opened" : "is missing");
		// one read, no buffer in between
		std::setvbuf(file.get(), nullptr, _IONBF, 0);
		auto size = std::filesystem::file_size(path, error);
		std::string bytes;
		if (error)
			throw FileProblem(path, "can't be read");
		bytes.resize_and_overwrite(static_cast<std::size_t>(size), [&](char* out, std::size_t count) { return std::fread(out, 1, count, file.get()); });
		if (bytes.size() != size)
			throw FileProblem(path, "can't be read");
		return bytes;
	}

	OutFile::OutFile(const std::filesystem::path& path, std::uint64_t at) : path_(path)
	{
		Changing(path);
		const auto error = TryFor(Patience, [&](std::error_code& failed) {
			errno = 0;
			file_.reset(Open(path, at ? "r+b" : "wb"));
			if (!file_)
				failed = std::error_code(errno ? errno : EIO, std::generic_category());
		});
		if (error)
			throw FileProblem(path, Unwritten(error == std::errc::no_space_on_device));
		std::setvbuf(file_.get(), nullptr, _IONBF, 0);
#ifdef _WIN32
		const bool there = _fseeki64(file_.get(), static_cast<long long>(at), SEEK_SET) == 0;
#else
		const bool there = fseeko(file_.get(), static_cast<off_t>(at), SEEK_SET) == 0;
#endif
		if (!there)
			throw FileProblem(path, Unwritten(false));
	}

	void OutFile::Write(std::span<const std::byte> bytes)
	{
		errno = 0;
		if (std::fwrite(bytes.data(), 1, bytes.size(), file_.get()) != bytes.size())
			throw FileProblem(path_, Unwritten(errno == ENOSPC));
	}

	void OutFile::Finish()
	{
		errno = 0;
#ifdef _WIN32
		const bool kept = _commit(_fileno(file_.get())) == 0;
#else
		const bool kept = fsync(fileno(file_.get())) == 0;
#endif
		if (std::fclose(file_.release()) != 0 || !kept)
			throw FileProblem(path_, Unwritten(errno == ENOSPC));
	}

	void WriteFile(const std::filesystem::path& path, std::span<const std::byte> bytes)
	{
		OutFile file(path);
		file.Write(bytes);
		file.Finish();
	}

	void MoveFileOver(const std::filesystem::path& from, const std::filesystem::path& to)
	{
		Changing(to);
		if (auto error = TryFor(Patience, [&](std::error_code& failed) { std::filesystem::rename(from, to, failed); }))
			throw FileProblem(to, Unwritten(error == std::errc::no_space_on_device));
	}

	void RemoveFile(const std::filesystem::path& path)
	{
		Changing(path);
		if (TryFor(Patience, [&](std::error_code& failed) { std::filesystem::remove(path, failed); }))
			throw FileProblem(path, "can't be removed");
	}

	bool DropFile(const std::filesystem::path& path)
	{
		try
		{
			Changing(path);
			std::error_code error;
			std::filesystem::remove(path, error);
			return !error;
		}
		catch (const std::exception&)
		{
			return false;
		}
	}

	void MakeFolder(const std::filesystem::path& path)
	{
		std::error_code error;
		if (std::filesystem::is_directory(path, error))
			return;
		Changing(path);
		std::filesystem::create_directories(path, error);
		if (error)
			throw FileProblem(path, Unwritten(error == std::errc::no_space_on_device));
	}

	std::shared_ptr<FileLock> FileLock::Take(const std::filesystem::path& path)
	{
		bool taken = false;
		std::intptr_t file = -1;
		TryFor(Patience, [&](std::error_code& failed) {
#ifdef _WIN32
			// no one else may write it, or move the folder it's in
			auto handle = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
			taken = handle == INVALID_HANDLE_VALUE && GetLastError() == ERROR_SHARING_VIOLATION;
			file = reinterpret_cast<std::intptr_t>(handle);
#else
			const int handle = open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0644);
			taken = handle >= 0 && flock(handle, LOCK_EX | LOCK_NB) != 0;
			// or removed by the one who had it, in between
			struct stat ours, there;
			taken = taken || (handle >= 0 && (fstat(handle, &ours) != 0 || stat(path.c_str(), &there) != 0 || ours.st_ino != there.st_ino));
			if (taken)
				close(handle);
			file = taken ? -1 : handle;
#endif
			if (taken)
				failed = std::make_error_code(std::errc::device_or_resource_busy);
		});
		if (taken)
			throw FileProblem(path, "is open in another editor");
		return file == -1 ? nullptr : std::shared_ptr<FileLock>(new FileLock(path, file));
	}

	FileLock::~FileLock()
	{
		std::error_code ignored;
#ifdef _WIN32
		CloseHandle(reinterpret_cast<HANDLE>(file_));
		// stays when another has it by now
		std::filesystem::remove(path_, ignored);
#else
		std::filesystem::remove(path_, ignored);
		close(static_cast<int>(file_));
#endif
	}

	std::filesystem::path LongPath(const std::filesystem::path& path)
	{
#ifdef _WIN32
		std::error_code error;
		auto whole = std::filesystem::absolute(path, error).lexically_normal();
		const auto& text = whole.native();
		// Windows stops at 260 without this, and what's in the folder needs some of them
		if (error || text.size() < 180 || text.starts_with(LR"(\\?\)"))
			return path;
		return text.starts_with(LR"(\\)") ? LR"(\\?\UNC\)" + text.substr(2) : LR"(\\?\)" + text;
#else
		return path;
#endif
	}

	bool SamePath(const std::filesystem::path& a, const std::filesystem::path& b)
	{
		if (a == b || a.empty() || b.empty())
			return a == b;
		std::error_code error;
		if (std::filesystem::equivalent(LongPath(a), LongPath(b), error))
			return true;
		return std::filesystem::absolute(a, error).lexically_normal() == std::filesystem::absolute(b, error).lexically_normal();
	}
}
