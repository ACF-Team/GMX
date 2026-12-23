#pragma once

#include <filesystem>
#include <span>
#include <string>

namespace gmx::editor
{
	/// Throws std::runtime_error
	std::string ReadFile(const std::filesystem::path& path);
	/// Throws std::runtime_error
	void WriteFile(const std::filesystem::path& path, std::span<const std::byte> bytes);
	inline void WriteFile(const std::filesystem::path& path, std::string_view text) { WriteFile(path, std::as_bytes(std::span(text))); }
	/// In place of any file there. Throws std::runtime_error
	void MoveFileOver(const std::filesystem::path& from, const std::filesystem::path& to);
	/// For messages
	std::string TextOf(const std::filesystem::path& path);
}
