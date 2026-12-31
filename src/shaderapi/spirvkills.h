// Whether a compiled pixel shader can throw a pixel away. What's hidden behind something can only be skipped before it's shaded when it
// can't, and a driver can go by whether there's a discard in it anywhere

#pragma once

#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

// Whether it gets to a discard with these specialization constants, by their numbers. A constant that isn't given can be anything
bool SpirvDiscards( const uint32_t *pCode, size_t nWords, const std::vector<std::pair<uint32_t, int32_t>> &constants );

// The same shader with its discards as places it never gets to. Empty when it has none
std::vector<uint32_t> SpirvWithoutDiscards( const uint32_t *pCode, size_t nWords );
