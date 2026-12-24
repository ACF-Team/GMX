#pragma once

#include "gmx/patching/patch_registry.h"
#include "gmx/platform/module.h"

#include <cstddef>
#include <filesystem>
#include <string>
#include <vector>

// What didn't work, for the player's menu and for whoever has to find out why: gmx_report.txt beside gmx.log, written when
// a patch fails. It has no paths, somebody may post it

namespace gmx
{
	struct FailedModule
	{
		std::string name;
		std::size_t applied = 0;
		std::vector<PatchFailure> failures;
		/// When it was linked, in seconds since 1970, 0 where that isn't known
		std::uint32_t built = 0;
	};

	/// Whether a module was linked after GMX was
	bool NewerThanGmx(const FailedModule& module);

	/// For the menu: "client.dll 9, engine.dll 5"
	std::string FailuresByModule(const std::vector<FailedModule>& modules);

	std::string MakeFailureReport(const std::vector<FailedModule>& modules);

	/// The seconds since 1970 an image was linked at
	std::uint32_t LinkTimeOf(const ModuleImage& image);

	inline constexpr const char* FailureReportName = "gmx_report.txt";
}
