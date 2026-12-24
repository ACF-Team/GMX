#include "editor/fgd.h"

#include <cstddef>
#include <cstdint>
#include <string>

// Each FGD includes itself under another name
extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size)
{
	const std::string text(reinterpret_cast<const char*>(data), size);
	gmx::editor::Fgd fgd;
	fgd.Read("a.fgd", text, [&](std::string_view) { return text; });
	return 0;
}
