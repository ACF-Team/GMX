#pragma once

#include "gmx/patching/site.h"

// materialsystem.dll's site for how bright a picture is to be (exposure_patch.h)

namespace gmx::client::sites
{
	/// CMatRenderContextBase::SetGoalToneMappingScale(float), which all its contexts have (materialsystem.dll 0x18003a630 in
	/// 2026.12.03): keeps it when it's finite. client.dll calls it twice a frame, with what it measured and then with the
	/// mean of the last ten
	inline constexpr Site SetGoalToneMappingScale = Site("CMatRenderContextBase::SetGoalToneMappingScale")
		.WithSignature(Windows64, "F3 0F 11 4C 24 10 8B 44 24 10 25 00 00 80 7F 3D 00 00 80 7F 74 08 F3 0F 11 89 ?? ?? ?? ?? C3");
}
