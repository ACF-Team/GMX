#pragma once

#include <memory>
#include <string>
#include <vector>

// A gmx_space's own sky: a skybox's six materials (materials/skybox/<name>rt.vmt and the like) as the shader API's SetSpace
// takes them

namespace gmx::client
{
	/// Asks for the skybox by its name, "" for the usual stars, and hands it to the shader API once it's there. Main thread,
	/// each frame
	void UseSkyTexture(const std::string& name);
}
