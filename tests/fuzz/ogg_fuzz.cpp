#include "editor/ogg.h"

#include <cstddef>
#include <cstdint>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size)
{
	static_cast<void>(gmx::editor::WavOfOgg({data, size}));
	return 0;
}
