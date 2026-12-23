#pragma once

#include "editor_qt/logic/properties.h"

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace gmx::editor
{
	/// What an FGD says of a class
	struct EntityInfo
	{
		struct Key
		{
			std::string name;
			std::string text;
			Property::Kind kind = Property::Kind::Text;
			std::string fallback;
			std::vector<Choice> choices;
			std::string icon;
		};
		struct Flag
		{
			std::uint32_t bit = 0;
			std::string text;
			bool fallback = false;
		};

		std::string classname;
		std::vector<Key> keys;
		std::vector<Flag> flags;
		std::vector<std::string> inputs;
		std::vector<std::string> outputs;
	};

	class EntityInfos
	{
	public:
		void Add(EntityInfo info) { infos_.insert_or_assign(info.classname, std::move(info)); }
		/// Null for a class no FGD has
		const EntityInfo* Find(std::string_view classname) const
		{
			auto info = infos_.find(classname);
			return info != infos_.end() ? &info->second : nullptr;
		}
		const std::map<std::string, EntityInfo, std::less<>>& All() const { return infos_; }

	private:
		std::map<std::string, EntityInfo, std::less<>> infos_;
	};
}
