#include "gmx/world/vtf.h"

#include <cstddef>
#include <cstdint>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size)
{
	for (const int most : {0, 128})
	{
		if (const auto texture = gmx::world::ParseVtf({data, size}, most))
			static_cast<void>(gmx::world::Decoded(*texture));
	}
	return 0;
}
