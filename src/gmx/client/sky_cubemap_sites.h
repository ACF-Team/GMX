#pragma once

#include "gmx/patching/site.h"

// materialsystem.dll's sites for the default cubemap (sky_cubemap.h)

namespace gmx::client::sites
{
	/// CTextureManager's default cubemap (materialsystem.dll 0x18004e160 in 2026.12.03): engine/defaultcubemap, or its .hdr one,
	/// kept once found. What's drawn away from any cubemap mirrors it. test eax, eax on the HDR type, then the one it kept
	inline constexpr Site DefaultCubemap = Site("CTextureManager's default cubemap")
		.InVTable("CTextureManager")
		.WithSlot(Windows64, 38)
		.WithSignature(Windows64, "48 89 4C 24 08 48 83 EC 58 E8 ?? ?? ?? ?? 48 89 44 24 30 48 8B 44 24 30 48 8B 00 48 8B 4C 24 30 FF 90 B0 01 00 00 85 C0");

	/// FindTexture(name, group, complain, additionalFlags)
	inline constexpr Value<int> FindTextureSlot = Value<int>("IMaterialSystem::FindTexture slot").With(Windows64, 79);
	inline constexpr Value<int> TextureAddRefSlot = Value<int>("ITexture::IncrementReferenceCount slot").With(Windows64, 10);
	inline constexpr Value<int> TextureIsErrorSlot = Value<int>("ITexture::IsError slot").With(Windows64, 15);
}
