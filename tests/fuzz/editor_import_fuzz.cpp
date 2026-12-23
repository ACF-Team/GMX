#include "editor/import_map.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>

// A VMF and its .meshes: how long the text is, the text, the rest

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size)
{
	std::uint32_t length = 0;
	if (size < sizeof(length))
		return 0;
	std::memcpy(&length, data, sizeof(length));
	const auto rest = std::span(data, size).subspan(sizeof(length));
	if (length > rest.size())
		return 0;
	(void)gmx::editor::ImportMap(std::string_view(reinterpret_cast<const char*>(rest.data()), length), rest.subspan(length));
	return 0;
}
