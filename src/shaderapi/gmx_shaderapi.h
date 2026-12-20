// What gmx.dll asks gmx_shaderapi.dll for, besides the interfaces the material system takes from it.
// Got with the DLL's CreateInterface, and shared by both sides, so plain types only

#pragma once

#define GMX_SHADERAPI_INTERFACE_VERSION "GmxShaderApi001"

class IGmxShaderApi
{
public:
	// Whether a Vulkan 1.3 device drives a monitor. Before the material system loads the DLL. reason gets why not
	virtual bool VulkanUsable( char *reason, int reasonSize ) = 0;
};
