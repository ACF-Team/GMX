#pragma once

#include "gmx/patching/site.h"

// client.dll's sites for the far plane (far_plane_patch.h)

namespace gmx::client::sites
{
	/// IViewRender::GetZFar
	inline constexpr Site GetZFar = Site("CViewRender::GetZFar")
		.InVTable("CViewRender")
		.WithSlot(Windows64, 28)
		.WithSignature(Windows64, "48 83 EC 38 48 8B 05 ?? ?? ?? ?? 48 8B 50 78 48 8D 48 78 48 85 D2");
}
