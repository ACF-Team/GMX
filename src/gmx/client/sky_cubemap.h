#pragma once

#include "gmx/patching/patch.h"

// The engine's default cubemap is black. A GMX map without cubemaps of its own (maps/<map>/cubemapdefault) gets one of
// its sky, made when the engine asks for it and kept in the mod's cache/gmx folder. What isn't near another one
// mirrors it

namespace gmx::client
{
	/// The map's own from here on, or the engine's. Before each frame, main thread
	void UseSkyCubemap();
	/// Its ITexture, null for the engine's
	void* CurrentSkyCubemap();

	class SkyCubemapPatch final : public Patch
	{
	public:
		std::string_view Name() const override { return "GMX maps' default cubemap"; }
		std::string_view Module() const override { return "materialsystem.dll"; }
		std::expected<void, std::string> Apply(const ModuleImage& image) override;
	};
}
