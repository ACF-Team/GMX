#pragma once

#include "editor/fgd.h"
#include "editor/region.h"
#include "editor_qt/logic/properties.h"

#include <cstdint>
#include <map>
#include <optional>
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
			FgdType type = FgdType::String;
			bool readOnly = false;
			std::string help = {};
		};
		struct Flag
		{
			std::uint32_t bit = 0;
			std::string text;
			bool fallback = false;
		};
		/// An input or output
		struct Port
		{
			Port(std::string name, std::string type = "void", std::string help = {}) : name(std::move(name)), type(std::move(type)), help(std::move(help)) {}
			Port(const char* name) : Port(std::string(name)) {}

			std::string name;
			/// Of its parameter, as FgdPort's
			std::string type;
			std::string help;
		};
		using Kind = FgdClass::Kind;

		std::string classname;
		std::vector<Key> keys;
		std::vector<Flag> flags;
		std::vector<Port> inputs;
		std::vector<Port> outputs;
		Kind kind = Kind::Point;
		std::string help = {};
		// how it's drawn

		std::optional<Box> size = std::nullopt;
		std::optional<std::array<std::uint8_t, 3>> color = std::nullopt;
		/// A material's or model's name, as the game has them. Empty for none
		std::string sprite = {};
		std::string model = {};
		/// All of them, those two too
		std::vector<FgdHelper> helpers = {};
	};
	EntityInfo InfoOf(const FgdClass& from);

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
		/// Tied to a mesh. One no FGD has goes by its name
		bool IsSolid(std::string_view classname) const;
		const std::map<std::string, EntityInfo, std::less<>>& All() const { return infos_; }
		/// Those that are solid, those that aren't, or all. now is there too, whatever it is
		std::vector<Choice> Classes(std::optional<bool> solid, std::string_view now) const;

	private:
		std::map<std::string, EntityInfo, std::less<>> infos_;
	};
}
