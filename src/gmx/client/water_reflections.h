#pragma once

// A stock map's water only shows a part of its reflection, but the engine draws the whole view for it. Here what's in
// the reflection is looked up in that part (world/map_water.h), so the picture is the same. The view and its projection
// stay as they are

namespace gmx::client
{
	void InstallWaterReflections();
	/// Reads the map's water, while it loads
	void ReadReflectingWater();
}
