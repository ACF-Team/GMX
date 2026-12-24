#include "editor/game_models.h"

#include "gmx/world/keyvalue_text.h"

#include <algorithm>
#include <cstring>

namespace gmx::editor
{
	std::optional<ModelInfo> ModelInfoOf(std::span<const std::uint8_t> mdl)
	{
		// studiohdr_t
		constexpr std::size_t hull = 104, view = 128, flags = 152, keyValues = 312, headerSize = 408;
		constexpr std::uint32_t staticProp = 0x10;
		if (mdl.size() < headerSize || std::memcmp(mdl.data(), "IDST", 4) != 0)
			return std::nullopt;
		const auto at = [&]<class T>(std::size_t place, T value) {
			std::memcpy(&value, mdl.data() + place, sizeof(value));
			return value;
		};
		ModelInfo info;
		info.isStatic = (at(flags, std::uint32_t()) & staticProp) != 0;
		// the box it's seen in, when it has one
		for (const auto from : {view, hull})
		{
			Box box;
			for (std::size_t axis = 0; axis < 3; ++axis)
			{
				box.low[axis] = at(from + axis * 4, 0.0f);
				box.high[axis] = at(from + 12 + axis * 4, 0.0f);
			}
			if (box.Finite() && box.low != box.high)
			{
				info.size = box;
				break;
			}
		}
		const auto start = at(keyValues, std::uint32_t()), size = at(keyValues + 4, std::uint32_t());
		if (start >= mdl.size())
			return info;
		const std::string_view text(reinterpret_cast<const char*>(mdl.data()) + start, std::min<std::size_t>(size, mdl.size() - start));
		const auto root = world::ParseKeyValueTree(text.substr(0, text.find('\0')));
		const auto* all = root.Child("mdlkeyvalue");
		if (const auto* data = all ? all->Child("prop_data") : nullptr)
		{
			info.physical = true;
			info.allowStatic = data->Number("allowstatic").value_or(0.0) != 0.0;
		}
		return info;
	}

	std::optional<ModelInfo> ReadModelInfo(const GameFiles& files, std::string_view model)
	{
		const auto bytes = files.Read("models/" + std::string(model));
		return bytes ? ModelInfoOf(*bytes) : std::nullopt;
	}

	const char* PropClassOf(const ModelInfo& info)
	{
		if (info.isStatic && (!info.physical || info.allowStatic))
			return "prop_static";
		return info.physical ? "prop_physics" : "prop_dynamic";
	}
}
