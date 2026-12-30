#pragma once

#include "gmx/client/sky_cubemap_sites.h"
#include "gmx/client/world_overlays_sites.h"
#include "gmx/patching/site.h"

// materialsystem.dll's interface slots for what a water material says (water.h). FindVar and the var's float are
// world_overlays_sites.h's, FindTexture sky_cubemap_sites.h's

namespace gmx::client::sites
{
	// IMaterialVar in 2026.09.17: CMaterialVar's, whose vtable is at materialsystem.dll 0x1800b3420
	inline constexpr Value<int> VarTextureSlot = Value<int>("IMaterialVar::GetTextureValue slot").With(Windows64, 0);
	inline constexpr Value<int> VarStringSlot = Value<int>("IMaterialVar::GetStringValue slot").With(Windows64, 6);
	/// The one with where to put it and how many
	inline constexpr Value<int> VarVectorSlot = Value<int>("IMaterialVar::GetVecValueInternal slot").With(Windows64, 28);
	/// Its MaterialVarType_t is the low four bits: IsDefined (0x1800270f0) takes 6 for undefined
	inline constexpr Value<std::ptrdiff_t> VarTypeOffset = Value<std::ptrdiff_t>("IMaterialVar's type").With(Windows64, 0x24);
	/// CTexture::GetTextureHandle(frame, channel) (0x18003e420), the shader API's for it
	inline constexpr Value<int> TextureHandleSlot = Value<int>("ITextureInternal::GetTextureHandle slot").With(Windows64, 43);
}
