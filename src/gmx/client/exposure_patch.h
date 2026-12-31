#pragma once

#include "gmx/patching/patch.h"

#include <array>

// On GMX maps the picture's brightness settles where the game would have it swing (exposure.h)

namespace gmx::client
{
	class ExposurePatch final : public Patch
	{
	public:
		std::string_view Name() const override { return "exposure"; }
		std::string_view Module() const override { return "materialsystem.dll"; }
		std::expected<void, std::string> Apply(const ModuleImage& image) override;
	};

	/// Before a main view is drawn. fov: degrees. Main thread
	void ExposureView(const std::array<float, 3>& angles, float fov);
}
