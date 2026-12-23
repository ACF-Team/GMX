#include "gmx/client/game_files.h"

#include "gmx/client/draw_host.h"

#include <cstdlib>

namespace gmx::client
{
	std::optional<std::vector<std::uint8_t>> ReadGameFile(const std::string& name)
	{
		return HostNow().ReadFile(name);
	}

	std::optional<world::Vmt> LoadVmt(const std::string& path)
	{
		auto bytes = ReadGameFile(path);
		if (!bytes)
			return std::nullopt;
		auto vmt = world::ParseVmt(std::string_view(reinterpret_cast<const char*>(bytes->data()), bytes->size()));
		if (!vmt)
			return std::nullopt;
		if (vmt->shader == "patch" && !vmt->include.empty())
		{
			auto included = LoadVmt(Normalized(vmt->include));
			if (!included)
				return std::nullopt;
			return world::Patched(*included, *vmt);
		}
		return *vmt;
	}

	std::optional<std::array<float, 3>> ColourOf(std::string_view value)
	{
		std::array<float, 3> rgb{};
		float scale = value.find('{') != std::string_view::npos ? 1.0f / 255.0f : 1.0f;
		std::string text(value);
		for (auto& c : text)
		{
			if (c == '[' || c == ']' || c == '{' || c == '}')
				c = ' ';
		}
		const char* at = text.c_str();
		char* end = nullptr;
		for (auto& component : rgb)
		{
			component = std::strtof(at, &end) * scale;
			if (end == at)
				return std::nullopt;
			at = end;
		}
		return rgb;
	}
}
