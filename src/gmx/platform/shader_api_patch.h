#pragma once

#include "gmx/patching/patch.h"

#include <string>
#include <string_view>

class IGmxShaderApi;

// The game draws on Vulkan: when the material system loads shaderapidx9.dll it gets gmx_shaderapi.dll, from beside
// gmx.dll, instead. Without a Vulkan 1.3 device, or with -gmx_d3d9, it gets the stock one, and GMX maps don't load

namespace gmx::platform
{
	/// The game keeps its own D3D9 renderer
	inline constexpr std::string_view D3D9Option = "-gmx_d3d9";
	/// Test aid: GMX maps load on Direct3D 9 too, to compare the two
	inline constexpr std::string_view TestD3D9MapsOption = "-gmx_test_d3d9_maps";

	class ShaderApiPatch final : public Patch
	{
	public:
		std::string_view Name() const override { return "shader api"; }
		std::string_view Module() const override { return "materialsystem.dll"; }
		std::expected<void, std::string> Apply(const ModuleImage& image) override;
	};

	/// Whether the game draws with gmx_shaderapi. Known once the material system has loaded its shader API. Any thread
	bool VulkanRenderer();
	/// Why the game doesn't draw on Vulkan, empty while it does or before it's known. Any thread
	std::string NoVulkanReason();
	/// gmx_shaderapi's own interface, null when the game doesn't draw with it. Any thread
	IGmxShaderApi* ShaderApi();
}
