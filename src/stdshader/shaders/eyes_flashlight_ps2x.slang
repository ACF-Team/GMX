// STATIC: "FLASHLIGHTDEPTHFILTERMODE"	"0..2"	[ps20b] [PC]
// STATIC: "FLASHLIGHTDEPTHFILTERMODE"	"0..2"	[ps30]  [PC]
// STATIC: "FLASHLIGHTDEPTHFILTERMODE"	"0..0"	[ps20b] [XBOX]

// DYNAMIC: "PIXELFOGTYPE"				"0..1"
// DYNAMIC: "FLASHLIGHTSHADOWS"			"0..1"	[ps20b]
// DYNAMIC: "FLASHLIGHTSHADOWS"			"0..1"	[ps30]

// TARGETS: ps20 ps20b ps30

#include "common_flashlight_fxc.slang"

// the generator only finds the depth sampler in this file, the inc uses it
DX9_DEPTH_SAMPLER( 4, FlashlightDepthSampler )

#include "eyes_flashlight_inc.slang"
