#include "gmx/memory/image_search.h"

#include <algorithm>
#include <string>

namespace gmx
{
	std::vector<std::uintptr_t> FindBytes(const ModuleImage& image, std::string_view bytes)
	{
		std::vector<std::uintptr_t> found;
		for (auto part : image.readable)
		{
			std::string_view haystack(reinterpret_cast<const char*>(part.data()), part.size());
			for (auto at = haystack.find(bytes); at != std::string_view::npos; at = haystack.find(bytes, at + 1))
				found.push_back(reinterpret_cast<std::uintptr_t>(part.data()) + at);
		}
		return found;
	}

	std::vector<std::uintptr_t> FindStrings(const ModuleImage& image, std::string_view text)
	{
		std::string terminated(1, '\0');
		terminated.append(text).push_back('\0');
		auto found = FindBytes(image, terminated);
		for (auto& address : found)
			++address;
		return found;
	}

	std::vector<const std::uintptr_t*> FindWords(const ModuleImage& image, std::uintptr_t value)
	{
		std::vector<const std::uintptr_t*> found;
		for (auto part : image.readable)
		{
			auto* words = reinterpret_cast<const std::uintptr_t*>(part.data());
			for (std::size_t i = 0; i < part.size() / sizeof(std::uintptr_t); ++i)
			{
				if (words[i] == value)
					found.push_back(&words[i]);
			}
		}
		return found;
	}

	bool IsReadable(const ModuleImage& image, std::uintptr_t address, std::size_t count)
	{
		return std::ranges::any_of(image.readable, [&](std::span<const std::byte> part) {
			auto start = reinterpret_cast<std::uintptr_t>(part.data());
			return address >= start && count <= part.size() && address - start <= part.size() - count;
		});
	}
}
