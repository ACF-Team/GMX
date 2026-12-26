#pragma once

#include "gmx/platform/module.h"

#include <cstdint>
#include <string_view>
#include <vector>

namespace gmx
{
	/// Everywhere these bytes are in the module, lowest first
	std::vector<std::uintptr_t> FindBytes(const ModuleImage& image, std::string_view bytes);

	/// Where a whole NUL-terminated string is in the module
	std::vector<std::uintptr_t> FindStrings(const ModuleImage& image, std::string_view text);

	/// The aligned words of the module that hold value
	std::vector<const std::uintptr_t*> FindWords(const ModuleImage& image, std::uintptr_t value);

	/// Whether count bytes from address can be read, all inside the module
	bool IsReadable(const ModuleImage& image, std::uintptr_t address, std::size_t count);
}
