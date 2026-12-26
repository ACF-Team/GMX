#include "gmx/platform/linux/elf_image.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <link.h>
#include <unistd.h>
#include <utility>
#include <vector>

namespace gmx::platform::linux_elf
{
	namespace
	{
		std::string Lowercase(std::string_view text)
		{
			std::string lower(text);
			std::ranges::transform(lower, lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			return lower;
		}

		/// Whole pages of the readable segments, joined where they touch. GCC 4.8's linker leaves 2 MB holes in between
		std::vector<std::span<const std::byte>> ReadableParts(const dl_phdr_info& info, std::uintptr_t low, std::uintptr_t high)
		{
			static const auto page = static_cast<std::uintptr_t>(sysconf(_SC_PAGESIZE));
			std::vector<std::pair<std::uintptr_t, std::uintptr_t>> parts;
			// PT_LOAD is in address order
			for (int i = 0; i < info.dlpi_phnum; ++i)
			{
				const auto& header = info.dlpi_phdr[i];
				if (header.p_type != PT_LOAD || !(header.p_flags & PF_R))
					continue;
				auto start = info.dlpi_addr + header.p_vaddr;
				auto end = (start + header.p_memsz + page - 1) & ~(page - 1);
				start = std::max(start & ~(page - 1), low);
				end = std::min(end, high);
				if (!parts.empty() && start <= parts.back().second)
					parts.back().second = std::max(parts.back().second, end);
				else
					parts.emplace_back(start, end);
			}
			std::vector<std::span<const std::byte>> readable;
			for (auto [start, end] : parts)
				readable.emplace_back(reinterpret_cast<const std::byte*>(start), end - start);
			return readable;
		}

		/// Every loadable segment, start of the first to end of the last; code is the executable ones'
		ModuleImage ImageOf(const dl_phdr_info& info)
		{
			std::uintptr_t low = UINTPTR_MAX, high = 0, codeLow = UINTPTR_MAX, codeHigh = 0;
			for (int i = 0; i < info.dlpi_phnum; ++i)
			{
				const auto& header = info.dlpi_phdr[i];
				if (header.p_type != PT_LOAD)
					continue;
				auto start = info.dlpi_addr + header.p_vaddr;
				auto end = start + header.p_memsz;
				low = std::min(low, start);
				high = std::max(high, end);
				if (header.p_flags & PF_X)
				{
					codeLow = std::min(codeLow, start);
					codeHigh = std::max(codeHigh, end);
				}
			}
			ModuleImage image;
			image.name = LogicalName(std::filesystem::path(info.dlpi_name ? info.dlpi_name : "").filename().string());
			image.base = low == UINTPTR_MAX ? info.dlpi_addr : low;
			if (low != UINTPTR_MAX)
			{
				image.image = {reinterpret_cast<const std::byte*>(low), high - low};
				image.readable = ReadableParts(info, low, high);
			}
			if (codeLow != UINTPTR_MAX)
				image.code = {reinterpret_cast<const std::byte*>(codeLow), codeHigh - codeLow};
			return image;
		}

		template <class Visit>
		void Walk(Visit visit)
		{
			dl_iterate_phdr(
				[](dl_phdr_info* info, std::size_t, void* data) {
					// the main program has no name
					if (!info->dlpi_name || !*info->dlpi_name)
						return 0;
					return (*static_cast<Visit*>(data))(*info) ? 1 : 0;
				},
				&visit);
		}
	}

	std::string LogicalName(std::string_view fileName)
	{
		auto name = Lowercase(fileName);
		if (!name.ends_with(".so"))
			return name;
		name.resize(name.size() - 3);
		if (name.ends_with("_srv"))
			name.resize(name.size() - 4);
		if (name.starts_with("lib"))
			name.erase(0, 3);
		return name + ".dll";
	}

	std::optional<ModuleImage> FindByName(std::string_view name)
	{
		auto wanted = Lowercase(name);
		std::optional<ModuleImage> found;
		Walk([&](const dl_phdr_info& info) {
			auto file = Lowercase(std::filesystem::path(info.dlpi_name).filename().string());
			if (file != wanted && LogicalName(file) != wanted)
				return false;
			found = ImageOf(info);
			return true;
		});
		return found;
	}

	std::optional<ModuleImage> FindContaining(const void* address)
	{
		auto at = reinterpret_cast<std::uintptr_t>(address);
		std::optional<ModuleImage> found;
		Walk([&](const dl_phdr_info& info) {
			auto image = ImageOf(info);
			auto start = reinterpret_cast<std::uintptr_t>(image.image.data());
			if (at < start || at >= start + image.image.size())
				return false;
			found = std::move(image);
			return true;
		});
		return found;
	}

	void ForEach(const std::function<void(const ModuleImage&)>& visit)
	{
		// collected first: a visitor may load more
		std::vector<ModuleImage> images;
		Walk([&](const dl_phdr_info& info) {
			images.push_back(ImageOf(info));
			return false;
		});
		for (const auto& image : images)
			visit(image);
	}
}
