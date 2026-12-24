#include "gmx/patching/failure_report.h"

#include "gmx/network_version.h"
#include "gmx/patching/target.h"
#include "gmx/platform/process.h"
#include "gmx/version.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <format>
#include <iterator>

namespace gmx
{
	namespace
	{
		std::string DateOf(std::uint32_t seconds)
		{
			if (!seconds)
				return "unknown date";
			return std::format("{:%Y-%m-%d %H:%M}", std::chrono::sys_seconds(std::chrono::seconds(seconds)));
		}

		std::uint32_t GmxBuilt()
		{
			static const std::uint32_t built = [] {
				auto own = platform::ModuleContaining(reinterpret_cast<const void*>(&GmxBuilt));
				return own ? LinkTimeOf(*own) : 0u;
			}();
			return built;
		}
	}

	std::uint32_t LinkTimeOf(const ModuleImage& image)
	{
#if defined(_WIN32)
		// the PE header's TimeDateStamp
		std::int32_t header = 0;
		std::uint32_t stamp = 0;
		if (image.image.size() < 0x40)
			return 0;
		std::memcpy(&header, image.image.data() + 0x3C, sizeof(header));
		if (header < 0 || static_cast<std::size_t>(header) + 12 > image.image.size())
			return 0;
		std::memcpy(&stamp, image.image.data() + header + 8, sizeof(stamp));
		return stamp;
#else
		(void)image;
		return 0;
#endif
	}

	bool NewerThanGmx(const FailedModule& module)
	{
		return module.built && GmxBuilt() && module.built > GmxBuilt();
	}

	std::string FailuresByModule(const std::vector<FailedModule>& modules)
	{
		std::string text;
		for (const auto& module : modules)
		{
			if (!module.failures.empty())
				text += std::format("{}{} {}", text.empty() ? "" : ", ", module.name, module.failures.size());
		}
		return text;
	}

	std::string MakeFailureReport(const std::vector<FailedModule>& modules)
	{
		std::string text;
		auto out = std::back_inserter(text);
		std::format_to(out, "GMX {} (network {}), built {}\n{}\n{}\n\n", Version, NetworkVersion, DateOf(GmxBuilt()), Describe(CurrentTarget()),
			platform::IsDedicatedServer() ? "dedicated server" : "game");
		for (const auto& module : modules)
		{
			if (module.failures.empty())
				continue;
			std::format_to(out, "{}: {} failed, {} applied. Built {}{}\n", module.name, module.failures.size(), module.applied, DateOf(module.built),
				NewerThanGmx(module) ? ", after this GMX" : "");
			for (const auto& failure : module.failures)
				std::format_to(out, "  {}\n    {}\n", failure.patch, failure.reason);
			text += "\n";
		}
		text += "Loaded:\n";
		std::vector<std::string> loaded;
		platform::ForEachLoadedModule([&](const ModuleImage& image) {
			if (platform::IsSystemModule(image))
				return;
			loaded.push_back(std::format("  {}, {}, {} KB\n", image.name, DateOf(LinkTimeOf(image)), image.image.size() / 1024));
		});
		std::ranges::sort(loaded);
		for (const auto& line : loaded)
			text += line;
		return text;
	}
}
