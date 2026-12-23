#include "editor/files.h"

#include <cstdio>
#include <format>
#include <memory>
#include <stdexcept>
#include <system_error>

namespace gmx::editor
{
	namespace
	{
		struct Close
		{
			void operator()(std::FILE* file) const { std::fclose(file); }
		};
		using File = std::unique_ptr<std::FILE, Close>;

		File Open(const std::filesystem::path& path, bool write)
		{
#ifdef _WIN32
			std::FILE* file = nullptr;
			_wfopen_s(&file, path.c_str(), write ? L"wb" : L"rb");
			return File(file);
#else
			return File(std::fopen(path.c_str(), write ? "wb" : "rb"));
#endif
		}
	}

	std::string TextOf(const std::filesystem::path& path)
	{
		auto text = path.u8string();
		return {text.begin(), text.end()};
	}

	std::string ReadFile(const std::filesystem::path& path)
	{
		auto file = Open(path, false);
		if (!file)
			throw std::runtime_error(std::format("{} can't be opened", TextOf(path)));
		// one read, no buffer in between
		std::setvbuf(file.get(), nullptr, _IONBF, 0);
		std::error_code error;
		auto size = std::filesystem::file_size(path, error);
		std::string bytes;
		if (error)
			throw std::runtime_error(std::format("{} can't be read", TextOf(path)));
		bytes.resize_and_overwrite(static_cast<std::size_t>(size), [&](char* out, std::size_t count) { return std::fread(out, 1, count, file.get()); });
		if (bytes.size() != size)
			throw std::runtime_error(std::format("{} can't be read", TextOf(path)));
		return bytes;
	}

	void WriteFile(const std::filesystem::path& path, std::span<const std::byte> bytes)
	{
		auto file = Open(path, true);
		if (file)
			std::setvbuf(file.get(), nullptr, _IONBF, 0);
		if (!file || std::fwrite(bytes.data(), 1, bytes.size(), file.get()) != bytes.size() || std::fclose(file.release()) != 0)
			throw std::runtime_error(std::format("{} can't be written", TextOf(path)));
	}

	void MoveFileOver(const std::filesystem::path& from, const std::filesystem::path& to)
	{
		std::error_code error;
		std::filesystem::rename(from, to, error);
		if (error)
			throw std::runtime_error(std::format("{} can't be written: {}", TextOf(to), error.message()));
	}
}
