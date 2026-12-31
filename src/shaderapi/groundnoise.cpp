#include "groundnoise.h"

#include <algorithm>
#include <vector>

void FillGroundNoise( unsigned char *pOut )
{
	const uint32_t CELLS = GROUND_NOISE_CELLS, TEXELS = GROUND_NOISE_TEXELS;
	static const float shares[4] = { 0.5f, 0.25f, 0.15f, 0.1f };
	// each row of cells' corners spread over the texels between them. A row of texels is in between two of those
	std::vector<float> spread[4];
	for ( uint32_t o = 0; o < 4; o++ )
	{
		const uint32_t steps = TEXELS / CELLS >> o, wide = CELLS * steps, seed = 17 + o;
		spread[o].resize( CELLS * wide );
		for ( uint32_t y = 0; y < CELLS; y++ )
		{
			float corners[CELLS + 1];
			for ( uint32_t x = 0; x < CELLS; x++ )
			{
				uint32_t h = x * 0x1F123BB5u ^ y * 0x5F356495u ^ seed * 0x9E3779B9u;
				h = ( h ^ ( h >> 15 ) ) * 0x2C1B3C6Du;
				h = ( h ^ ( h >> 12 ) ) * 0x297A2D39u;
				h ^= h >> 15;
				corners[x] = (float)( h >> 8 ) * ( 1.0f / 16777216.0f );
			}
			corners[CELLS] = corners[0];
			for ( uint32_t x = 0; x < wide; x++ )
			{
				const float f = (float)( x % steps ) / steps, t = f * f * ( 3.0f - 2.0f * f );
				spread[o][y * wide + x] = corners[x / steps] + ( corners[x / steps + 1] - corners[x / steps] ) * t;
			}
		}
	}
	std::vector<float> row( TEXELS );
	for ( uint32_t y = 0; y < TEXELS; y++, pOut += TEXELS )
	{
		std::fill( row.begin(), row.end(), 0.5f / 255.0f );
		for ( uint32_t o = 0; o < 4; o++ )
		{
			const uint32_t steps = TEXELS / CELLS >> o, wide = CELLS * steps, cell = y / steps % CELLS;
			const float f = (float)( y % steps ) / steps, t = f * f * ( 3.0f - 2.0f * f );
			const float *pHigh = &spread[o][cell * wide], *pLow = &spread[o][( cell + 1 ) % CELLS * wide];
			for ( uint32_t from = 0; from < TEXELS; from += wide )
			{
				for ( uint32_t x = 0; x < wide; x++ )
					row[from + x] += ( pHigh[x] + ( pLow[x] - pHigh[x] ) * t ) * shares[o];
			}
		}
		for ( uint32_t x = 0; x < TEXELS; x++ )
			pOut[x] = (unsigned char)( row[x] * 255.0f );
	}
}
