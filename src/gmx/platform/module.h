#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace gmx
{
	struct ModuleImage
	{
		/// Lowercase file name, e.g. "engine.dll"
		std::string name;
		std::uintptr_t base = 0;
		/// Every executable section, start of the first to end of the last
		std::span<const std::byte> code;
		/// The whole mapped image, headers included
		std::span<const std::byte> image;
		/// What can be read of it, lowest first. ELF segments can have holes between them
		std::vector<std::span<const std::byte>> readable;
	};
}

namespace gmx::platform
{
	/// Where the game's filesystem (CFileSystem_Stdio) is: its own module on Windows, inside the dedicated server's on
	/// 64-bit Linux
#if defined(_WIN32)
	inline constexpr std::string_view FileSystemModule = "filesystem_stdio.dll";
#else
	inline constexpr std::string_view FileSystemModule = "dedicated.dll";
#endif

	std::optional<ModuleImage> FindLoadedModule(std::string_view name);

	std::optional<ModuleImage> ModuleContaining(const void* address);

	/// An exported function or variable, null if there's none by that name
	void* FindExport(const ModuleImage& image, std::string_view name);

	/// One of the operating system's own
	bool IsSystemModule(const ModuleImage& image);

	void ForEachLoadedModule(const std::function<void(const ModuleImage&)>& visit);
}
