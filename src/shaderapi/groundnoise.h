// The noise a heightmap's ground materials are tinted by, as a texture

#pragma once

#include <cstdint>

const uint32_t GROUND_NOISE_CELLS = 256;		// it repeats after these
const uint32_t GROUND_NOISE_TEXELS = 2048;		// along each side

// gmx_ground.slang's GmxGroundNoise with the seed 17, from 0 to 255, a texel's middle on the corners of its finest cells
void FillGroundNoise( unsigned char *pOut );
