#include "editor_qt/logic/entity_info.h"

#include "gmx/world/vmt.h"

#include <algorithm>
#include <charconv>

namespace gmx::editor
{
	namespace
	{
		using Kind = Property::Kind;

		Kind KindOf(FgdType type)
		{
			switch (type)
			{
			case FgdType::Integer:
			case FgdType::Float:
			case FgdType::NodeDest:
			case FgdType::AngleNegativePitch:
				return Kind::Number;
			case FgdType::Choices:
				return Kind::Choice;
			case FgdType::Color255:
				return Kind::Color;
			default:
				return Kind::Text;
			}
		}

		/// Of what the browser has for it. Empty for none
		std::string IconOf(FgdType type)
		{
			switch (type)
			{
			case FgdType::Sound:
				return "sound";
			case FgdType::Studio:
				return "box";
			case FgdType::Material:
			case FgdType::Sprite:
			case FgdType::Decal:
				return "material";
			default:
				return {};
			}
		}

		std::string FirstOf(const FgdClass& from, std::string_view helper)
		{
			const auto* found = from.Helper(helper);
			return found && !found->parameters.empty() ? world::Normalized(found->parameters[0]) : std::string();
		}
	}

	EntityInfo InfoOf(const FgdClass& from)
	{
		EntityInfo info;
		info.classname = from.name;
		info.kind = from.kind;
		info.help = from.description;
		for (const auto& key : from.keys)
		{
			if (key.type == FgdType::Flags && key.name == "spawnflags")
			{
				for (const auto& item : key.items)
				{
					std::uint32_t bit = 0;
					std::from_chars(item.value.data(), item.value.data() + item.value.size(), bit);
					info.flags.push_back({bit, item.text, item.on});
				}
				continue;
			}
			EntityInfo::Key made{key.name, key.text, KindOf(key.type), key.fallback, {}, IconOf(key.type), key.type, key.readOnly, key.description};
			for (const auto& item : key.items)
				made.choices.push_back({item.value, item.text.empty() ? item.value : item.text});
			info.keys.push_back(std::move(made));
		}
		for (const auto& port : from.inputs)
			info.inputs.emplace_back(port.name, port.type, port.description);
		for (const auto& port : from.outputs)
			info.outputs.emplace_back(port.name, port.type, port.description);
		if (from.size)
		{
			const auto& [low, high] = *from.size;
			info.size = Box{{low[0], low[1], low[2]}, {high[0], high[1], high[2]}};
		}
		info.color = from.color;
		info.sprite = FirstOf(from, "iconsprite");
		info.model = FirstOf(from, "studio");
		if (info.model.empty())
			info.model = FirstOf(from, "studioprop");
		info.helpers = from.helpers;
		return info;
	}

	bool EntityInfos::IsSolid(std::string_view classname) const
	{
		if (const auto* info = Find(classname))
			return info->kind == EntityInfo::Kind::Solid;
		return classname.starts_with("func_") || classname.starts_with("trigger_");
	}

	std::vector<Choice> EntityInfos::Classes(std::optional<bool> solid, std::string_view now) const
	{
		std::vector<Choice> classes;
		for (const auto& [name, info] : infos_)
		{
			if (!solid || *solid == (info.kind == EntityInfo::Kind::Solid) || name == now)
				classes.push_back({name, name});
		}
		if (!now.empty() && !infos_.contains(now))
			classes.insert(classes.begin(), {std::string(now), std::string(now)});
		return classes;
	}
}
