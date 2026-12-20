// What gmx.dll asks gmx_shaderapi.dll for, besides the interfaces the material system takes from it.
// Got with the DLL's CreateInterface, and shared by both sides, so plain types only

#pragma once

#define GMX_SHADERAPI_INTERFACE_VERSION "GmxShaderApi001"

class IGmxShaderApi
{
public:
	// Whether a Vulkan 1.3 device drives a monitor. Before the material system loads the DLL. reason gets why not
	virtual bool VulkanUsable( char *reason, int reasonSize ) = 0;

	// The game's device as an IDirect3DDevice9, for drawing on the render thread in between the shader API's own calls.
	// Null until the device is made
	virtual void *D3D9Device() = 0;
	// How many times the device has been reset, as a new video mode does
	virtual int DeviceResets() = 0;
	// Called on the render thread before each frame is presented, with D3D9Device
	virtual void SetPresentCallback( void ( *callback )( void *device ) ) = 0;
	// The textures the device makes on this thread go to seen, as IDirect3DTexture9s, until it's called with null
	virtual void WatchTexturesMade( void ( *seen )( void *context, void *texture ), void *context ) = 0;
	// Video memory in use and what the driver allows, in bytes
	virtual bool VideoMemory( long long *used, long long *budget ) = 0;
};
