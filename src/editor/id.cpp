#include "editor/id.h"

#include <charconv>
#include <random>

namespace gmx::editor
{
	Id Id::New()
	{
		// the system's own randomness each time: two people's editors never share a seed
		thread_local std::random_device device;
		Id id;
		while (!id)
			id.value = (static_cast<std::uint64_t>(device()) << 32) | device();
		return id;
	}

	std::optional<Id> Id::Parse(std::string_view text)
	{
		if (text.size() != 16)
			return std::nullopt;
		Id id;
		auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), id.value, 16);
		if (error != std::errc() || end != text.data() + text.size() || !id)
			return std::nullopt;
		return id;
	}

	std::string Id::Text() const
	{
		std::string text(16, '0');
		for (int i = 0; i < 16; ++i)
			text[i] = "0123456789abcdef"[(value >> (60 - 4 * i)) & 15];
		return text;
	}
}
