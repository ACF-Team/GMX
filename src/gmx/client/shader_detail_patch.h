#pragma once

#include "gmx/patching/patch.h"

// Low shader detail (mat_reducefillrate 1) draws with the game's DirectX 8 shaders, which gmx_shaderapi doesn't have.
// On Vulkan shader detail stays high

namespace gmx::client
{
	class ShaderDetailPatch final : public Patch
	{
	public:
		std::string_view Name() const override { return "shader detail"; }
		std::string_view Module() const override { return "materialsystem.dll"; }
		std::expected<void, std::string> Apply(const ModuleImage& image) override;
	};
}
